# Driver binding records

A MOD file carries boot metadata for drivers linked into the selected ROM image. The kernel placement checker derives the logical entry addresses from linked instruction boundaries and binds them to their CODE view and required DATA views. The ROM image provides the executing bytes and the dedicated state, font and cache backing. [Memory](memory.md) describes when those pages are visible.

[System generation](../tools/systemgen.py) selects the drivers and their load order. The checked link matches endpoint, dependency and publication declarations to the linked owners. The [module producer](../tools/modpack.py) serializes that result. Image packing checks the recovery store's MOD contents and `drivers.man` order against the same checked link.

## Header and tables

The stream starts with a 16-byte `KDRV` header. It continues with 8-byte endpoint records, 4-byte dependency records and 20-byte publication records. A 32-byte link-generation digest follows the last table. The table counts and fixed trailer determine the exact file size. Their maxima are eight endpoints, eight dependencies and twelve publications per driver. [mod.h](../formats/include/mod.h) owns the C representations.

| Offset | Bytes | Field |
|---:|---:|---|
| 00h | 4 | `KDRV` magic |
| 04h | 1 | Endpoint count |
| 05h | 1 | Dependency count |
| 06h | 1 | Publication count |
| 07h | 1 | Bulk owner kind, with 0 for none, 1 for cache and 2 for font |
| 08h | 2 | Boot entry, or `FFFFh` |
| 0Ah | 2 | Init entry, or `FFFFh` |
| 0Ch | 2 | Binding, with CODE view ID in the low byte and DATA5/6 in bits 8/9 |
| 0Eh | 2 | Bytes assigned to the bulk extent |

Words are little-endian. Each entry PC is logical in the selected CODE view. Zero in a dependency record denotes an unavailable optional dependency. Endpoint numbers and publications identify providers independently of application handles.

### Endpoint row

| Offset | Bytes | Field |
|---:|---:|---|
| 00h | 1 | `class` |
| 01h | 1 | `instance` |
| 02h | 1 | `version` |
| 03h | 1 | `flags` |
| 04h | 2 | `number` |
| 06h | 2 | `dispatch` |

`flags` holds the endpoint's capabilities ([mod.h](../formats/include/mod.h)):

| Bit | Name | Meaning |
|---:|---|---|
| 01h | `MOD_EP_REENTRANT` | The endpoint may be entered while one of its requests is live |
| 02h | `MOD_EP_RELEASE` | The nucleus sends `KOS_OP_RELEASE` when an exclusive channel, or the last channel naming an object, goes |
| 04h | `MOD_EP_EVENTS` | The endpoint takes `KOS_OP_SUBSCRIBE` |
| 08h | `MOD_EP_REGISTER` | `dispatch` is a register-ABI handler of the channel call |

Every endpoint carries `MOD_EP_REGISTER`; the bit replaced the interim version bit 80h. The module producer sets it for each endpoint whose manifest names an `"abi"`. The value `"register"` means an assembly handler that takes the message registers directly. The value `"c"` means a C body behind a generated shim. The producer, the placement checker and the loader all refuse an endpoint without the bit. For a C endpoint, `dispatch` is the shim (`_<body>_shim`), not the body. The checker generates one shim per C endpoint in the driver's own CODE group and pins its bytes: `CALL kos_c_enter`, `CALL <body>`, `JP kos_c_leave`. [Driver development](driver-development.md#handlers-and-the-request) describes the handler contract.

### Dependency row

| Offset | Bytes | Field |
|---:|---:|---|
| 00h | 1 | `class` |
| 01h | 1 | `instance` |
| 02h | 2 | `number` |

### Publication row

| Offset | Bytes | Field |
|---:|---:|---|
| 00h | 16 | `name` |
| 10h | 1 | `type` |
| 11h | 1 | `number` |
| 12h | 1 | `object` |
| 13h | 1 | `flags` |

### Link-generation trailer

The composer verifies the checked IHX and MAP artifacts and appends one 32-byte SHA-256 digest to every record. Its input is the ASCII prefix `KDRV link generation` followed by a zero byte, the 32 decoded bytes of the IHX SHA-256 digest and the 32 decoded bytes of the MAP SHA-256 digest in that order. Image packing recomputes the identity from the verified link, checks every record against it and checks the selected manifest order. The loader includes the trailer in its exact file-size check.

## Installation and lifetime

`drivers.man` names the required MOD files in load order as 24-byte NUL-padded filenames. Reset installs the linked ROM pages and reserves the physical objects. The loader checks each recovery record, installs its endpoints and publications, and calls its boot and init entries within their prepared views. Boot runs with IRQs masked. Init receives the fixed callback table and a borrowed array of dependency numbers. A driver copies any numbers it retains.

Endpoint admission checks that a cache or font extent has backing in the
selected boot objects and that every page it consumes is owned by the
nucleus. A record with unavailable backing is refused before publishing
any endpoint from that record or using its initializer.

A required driver failure stops boot with earlier installations intact. A completed load may be invoked again without reinstalling the records. Driver backing persists for the life of the system.

## Implementation locator

[Format records](../formats/include/mod.h) · [Runtime bootstrap API](../drivers/include/driver.h) · [Loader](../kernel/driver/driver_loader.c) · [Channel call and handler shim halves](../kernel/ipc/ipc_call.asm) · [Driver services](../kernel/ipc/ipc.c) · [Endpoint install](../kernel/ipc/install.c) · [Shim generator](../tools/kernelplace.py) · [Manifest ownership](../drivers/manifests.md) · [Host packer](../tools/modpack.py)

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [Devices](devices.md) · [Namespace](vfs.md) · [Recovery store](romfs-format.md)
