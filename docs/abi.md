# Register ABI

KEX2 format 4 programs require EXE ABI 6. Rebuild earlier applications and all contained executables with the matching SDK. ABI 5 executables may assume that handles from different processes are distinct. Resource numbers now resolve in the caller’s own tables. START returns KOS_EABI (1Ah) before allocating child resources. See [executable identity](exe-format.md).

## The assembly interface

This is the assembly-facing register/crossing reference for programs. [Public ABI headers](../abi/kos/syscall.h) own selectors and packed records; SDK headers own C signatures. The C compiler's private calling convention is not the syscall ABI.

The ABI is the point at which an independently built program asks the operating system to perform an operation. Its definition must remain meaningful even when the caller and nucleus were compiled with different internal layouts. It describes the selector, registers, byte layout of arguments, result convention and state that survives the crossing. In contrast, an ordinary SDCC function call depends on the compiler's convention for passing parameters, saving registers and returning values.

An SDK function is the bridge between those two contracts. It can accept ordinary C arguments, load a register message or construct a packed request, invoke the register ABI and translate the result back to the C interface. An assembly program can construct the same request without using the C wrapper. Neither program needs to know the nucleus's link address, internal C signature or prepared CODE placement.

The Z80's RST instruction is useful for such a boundary because its entry address is fixed. KonaOS installs a low-page trampoline in each executable context rather than requiring the nucleus to occupy the application's ordinary address space. The ABI is thus independent of the physical pages that contain either computation.

## Why there are three RST entry points

KonaOS has one general syscall entry, **RST 30h**, one channel-call entry, **RST 20h**, and a smaller, specialized mapping entry, **RST 28h**. All three enter nucleus code through fixed Z80 vectors, but they do different jobs.

| Entry | Job | Arguments and execution |
|---|---|---|
| `RST 30h` | General services: binding and releasing channels, namespace operations, processes, allocation and preparation or release of view descriptors. | A selects the service; most calls use a packed argument block in low memory. Dispatch can select prepared service CODE with the caller's saved interrupt state. |
| `RST 20h` | A call on a bound channel: file and device operations including SERIAL output. | A names the channel; B, DE and HL carry the operation and two argument words; IX and IY name at most one caller buffer. A fixed dispatcher validates the handle and the buffer and enters the provider. |
| `RST 28h` | Change visibility using prepared DATA views or enter/leave a CODE segment. | H selects the operation; L carries a view id or activation cookie, with E also used by REPLACE. A short fixed-code path changes the selected zone with maskable interrupts disabled, then restores the caller's interrupt state. |
| `RST 38h` | Not a call. It ends the program with status `EFAULT`, and is what a jump into a [closed zone](memory.md) runs into. | none |

The channel call is separate from RST 30h because it is the hot path: a file read or a SERIAL write is a register message, not an argument block, so the crossing lends no page and copies no record. The handle was checked once at BIND; each call compares the handle's row, generation and owner, captures the buffer and enters the provider. [Channel calls](#channel-calls) gives the registers.

The RST 28h split keeps repeated mapping operations small. Preparing a view involves checking an object range, finding its backing pages and allocating a descriptor. That work belongs on the general syscall path. Opening the prepared view only needs to check its identity and current use, save the preceding view and install the zone's pages. It does not need an argument block, a provider call or another pass through the general dispatcher. CODE ENTER similarly uses a prepared descriptor, while taking an activation slot to remember where to return.

For example, a program allocates an XMEM object and prepares a DATA view through `RST 30h`. It can then OPEN the view, process its bytes and CLOSE it through `RST 28h`, repeating that sequence without preparing the same view again. The loader prepares CODE descriptors; permanent SDK veneers use `RST 28h` to enter and leave them around calls between segments.

There is also a difference in the return path. An ordinary `RST 30h` or `RST 20h` call returns with the exact working map it found on entry. A successful `RST 28h` operation deliberately returns with the selected zone changed; closing a view or leaving an activation restores its predecessor. The code finishing the transition and the process stack must therefore stay outside the replaceable zones. A failed mapping operation leaves the visible map unchanged.

The register-preservation rules of each entry are listed below. `RST 28h` still checks ownership, nesting and descriptor validity; it is a compact mapping interface, not unchecked access to the DAT.

## System entry from a working map

RST 30h transfers from a working process map through common code to the system context. The gate lends the process's page zero at system entry 0 so low argument blocks stay visible. The working identity is the physical page number of the process's low page; its complete mapping is the eight-entry working image. [Memory](memory.md) explains the DAT contexts and pages.

### Why syscall records live in low memory

A system call changes the logical-to-physical map. If the dispatcher tried to follow an arbitrary C pointer after switching contexts, that pointer could refer to nucleus or driver memory instead of the application bytes. KonaOS reserves a stable crossing convention: the request record lies in the ordinary caller's low page, and the gate lends that page to the system context. The record's logical address remains useful during dispatch.

A larger buffer named by the record need not occupy this low page. Its meaning is recovered from the map captured on entry. The distinction allows a small stable request record to describe data located in a higher primary page or an active DATA zone. Provider-facing descriptors express the resulting bounded physical access without passing a raw process pointer across the provider boundary.

The low vectors and startup block are not ordinary syscall scratch. Use the admitted argument and buffer ranges listed below. These are architectural requirements for the crossing, not merely SDK implementation preferences.

## Gate and dispatcher

The common gate saves and restores crossing state. The fixed dispatcher validates selectors and enters prepared CODE through shared gates. Namespace/IPC routing produces typed provider results. SDK wrappers marshal into serialized low data and translate carried errors into their documented C return values.

The gate has to preserve an interrupted computation while another execution environment uses the same CPU. Its tasks are more extensive than saving registers in a conventional subroutine: it must retain the return address, preserve the actual mapping, choose a stack that remains accessible, establish the nucleus's mapping and reconstruct the caller's context when the operation ends.

Dispatch takes place in fixed nucleus code, and selects prepared service or driver CODE when needed. A syscall's selector determines a system operation; a channel call's handle identifies a typed object and its B register a protocol operation. Those are two separate entries. The syscall gate does not need a selector for every operation offered by every device, and the channel call does not pass through the selector table.

## Registers and results

| Boundary | Contract |
|---|---|
| RST 30h input | A = selector; HL = argument-block logical address where required |
| Carried error | Carry set, A = errno |
| Successful gate result | Carry clear, HL = primary result |
| Preserved on ordinary returning syscall path | BC, DE, IX, IY, caller SP, exact working map and saved IFF state |
| Unspecified/result state | AF/HL are result state; other flags and alternate registers have no general syscall guarantee |

[Syscall](../abi/kos/syscall.h), [object/namespace](../abi/kos/object.h), [XMEM/view/personality](../abi/kos/xmem.h), [RT](../abi/kos/rt.h), [diagnostic](../abi/kos/diag.h) and [segment](../abi/kos/seg.h) headers own the full selector/argument inventory. Unknown selectors produce `ENOSYS`; reserved XMEM mapping selectors refuse rather than implementing a second map model.

Nonreturning lifecycle operations and event transfer use their own continuation/frame paths rather than the ordinary return row.

### Channel calls

A channel call is a register message on a handle returned by BIND. The [channel-call header](../abi/kos/ipc.h) owns the buffer word; each protocol header owns its operations and reply words.

| Boundary | Contract |
|---|---|
| RST 20h input | A = handle (bits 0–4 row, 5–7 generation); B = operation; DE, HL = argument words; IX = buffer address; IY = buffer word, 0 for no buffer (IX is then ignored) |
| Buffer word | Bits 0–12 length 1–4096; bit 13 forward, refused from a program; bits 14–15 direction: 1 IN (the provider reads it), 2 OUT (the provider writes it), 3 INOUT |
| Structural refusal | Carry set, A = errno: EINVAL for a stale, foreign or out-of-range handle or an inadmissible buffer; ENODEV, EBUSY or ENOSPC when the endpoint is absent, busy and not reentrant, or the call depth is full |
| Provider reply | Carry clear; HL = signed result (negative = −errno from the provider); DE and BC = two reply words, defined by the operation |
| Preserved | IX, IY, SP, the exact working map and the saved IFF state |
| Not preserved | AF, BC, DE and HL are result state; the alternate BC is scratch |

The crossing selects the system bank without writing a DAT entry; page zero is not lent, so a channel call has no argument block in low memory. A buffer is captured on entry as its address, length, direction and the two physical pages it can touch. The provider never sees the caller's pointer: it names the buffer by a request token and moves bytes with the nucleus copy services, which refuse a range or direction outside the capture.

The SDK's typed entry is `kos_call(handle, &msg)` with a 14-byte `struct kos_msg` (op, a refused flag, DE, HL, buffer, buffer word, and the two reply words). It returns HL; after a structural refusal it returns `-errno` and sets `refused`. [SDK](sdk.md) describes the wrappers built on it.

### Interpreting the result of a service request

There are two questions after a channel call: did the crossing and request dispatch succeed, and what did the provider report about its operation? An invalid handle or buffer prevents the system from reaching the endpoint. A valid, dispatched READ can still return a negative I/O error from the provider. These cases must not be treated as interchangeable.

```mermaid
flowchart TB
    Entry["RST 20h returns"] --> Carry{"Carry set?"}
    Carry -->|Yes| Error["errno in A<br/>The provider did not run; the buffer is untouched"]
    Carry -->|No| Result["HL: signed provider result<br/>DE, BC: reply words"]
    Result --> Sign{"Negative?"}
    Sign -->|Yes| ProtocolError["Protocol error"]
    Sign -->|No| Success["Operation-specific result"]
```

A structural refusal leaves the buffer and the reply words meaningless, so a wrapper checks carry (the SDK's `refused`) before it reads DE, BC or an OUT buffer. For a read, a positive count is progress, not necessarily the full request. For a failed device write, a negative result does not certify that no earlier bytes were emitted.

This distinction lets one gate carry many protocol vocabularies while retaining a consistent structural failure convention. The RST 30h binary records follow.

### RST 30h selector inventory

Fields are listed in increasing address order. The widths are in bits. A field of type u16 used as a pointer is a logical address in the caller's map. Set reserved fields to zero. Unless a row says otherwise, its HL result is the carry-clear result; refusals use carry set with errno in A. No selector returns a signed provider status; that is the channel call's result.

| number | name | block (in) | result | Details |
|---|---|---|---| --- |
| `00h` | `EXIT` | `{status:u16}` | does not return | [Process exit](architecture.md#5-from-shell-to-child-and-back) |
| `04h` | `GETINFO` | Writable 6-byte record at the input HL address | `HL` = 6 bytes written | [Returned record](#returned-records), [process identity](memory.md#working-images-and-stack-reservations) |
| `05h` | `START` | Four u16 path, length, tail, length fields, three bytes for flags, output and input, then a u16 extent pointer | On success HL = 0 and the first six bytes become a WAIT request. | [Loading an EXE](exe-format.md#admission-and-loading) |
| `06h` | `BIND` | `{path:u16, length:u16, flags:u16, type:u8 out, reserved:u8}` | `HL` = handle and `type` written, or [pathless control result](../abi/kos/object.h) when both path fields are zero | [Paths and bindings](vfs.md#paths-and-bindings) |
| `07h` | Reserved | — | `ENOSYS` | Unassigned; returns `ENOSYS`. Channel calls use [RST 20h](#channel-calls). |
| `08h` | `UNBIND` | `{handle:u8}` | `HL` = 0 | [Releasing bindings](vfs.md#from-bind-to-exit) |
| `09h` | `NS_ENUM` | `{path:u16, length:u16, cookie:u16 in/out, out:u16, out_size:u16, count:u16 out}` | `HL` = entries written | [Enumeration](vfs.md#resolving-a-relative-name) |
| `0Ah` | `CHDIR` | `{path:u16, length:u16}` | `HL` = 0 | [Current directories](vfs.md#current-directories-and-synchronous-children) |
| `0Bh` | `GETCWD` | `{buffer:u16, length:u16}` | `HL` = length without the NUL | [Current directories](vfs.md#current-directories-and-synchronous-children) |
| `0Ch` | `REBOOT` | none | External reset does not return. Missing IOC gives ENODEV, an RT conflict gives EBUSY, and a returning reset attempt gives EIO. | [Reboot](boot.md#power-on-reboot-and-returning-to-the-console) |
| `0Dh` | `NOTIFY` | `{handle:u8, reserved:u8, handler:u16, trampoline:u16}` | `HL` = 0 | [Event delivery](architecture.md#10-interrupts-events-and-real-time-nmi), [timer notifications](devices.md#timer-notifications-and-real-time-sample-deadlines) |
| `0Eh` | `EVENT_RETURN` | none | Resumes retained event frame. Invalid call returns `EINVAL` | [Event return](architecture.md#10-interrupts-events-and-real-time-nmi), [permanent storage](#interrupt-state-and-permanent-storage) |
| `0Fh` | `PERSONALITY` | `{list:u16, count:u8, operation:u8, entry:u16}` | Operation 0: accepted takeover does not return. Operation 1 (RESOLVE): 8 page numbers at `entry`, `HL` = first page of the running image. Each of the eight list records is `{handle:u16, page:u8, reserved:u8}`. | [Takeover request](personalities.md#admission-record), [pages outside the map](personalities.md#pages-outside-the-map), [handoff](personalities.md#the-irreversible-handoff) |
| `10h` | `RT_REGISTER` | `{handler:u16}` | Carry clear: `HL` = 0. Carry set: A = `KOS_EINVAL` for an invalid block or handler outside the RT region; A = `KOS_EBUSY` if another process owns the route. | [RT ownership and NMI](architecture.md#10-interrupts-events-and-real-time-nmi), [PCM region](snd-sdk.md#pcm-common-region) |
| `11h` | `RT_RELEASE` | none | Carry clear: `HL` = 0, including when the caller owns nothing. Leaves another owner unchanged; does not stop the clock. No operation-specific error. | [RT release](snd-sdk.md#stopping-playback-is-an-ownership-transition) |
| `12h` | `RT_INFO` | `{buffer:u16}` | Carry clear: `HL` = 0 and an 8-byte record at `buffer`. Carry set: A = `EINVAL` for an invalid block/output range, or `EFAULT` if the copy fails. | [Returned record](#returned-records), [PCM region](snd-sdk.md#pcm-common-region) |
| `13h` | `NS_OP` | `{op:u8, reserved:u8, path:u16, length:u16, path2:u16, length2:u16}` | `HL` = 0. RENAME names the new path in `path2`/`length2`; STAT writes a 16-byte `struct kfs_stat` at `path2`. | [Namespace operations](vfs.md#namespace-operations) |
| `14h` | `SETTING` | `{operation:u8, length:u8, name:u16, value:u16}` | GET: `HL` = size of the value. SET, NAME: `HL` = 0. Carry set: A = `ENOENT`, `EINVAL`, `ENOSPC` or `EIO`. | [Settings](settings.md), [request](../abi/kos/setting.h) |
| `15h` | `EXEC_ORIGIN` | `{buffer:u16, capacity:u16}` | `HL` = canonical origin length excluding the NUL. Copies the entire path plus NUL on success. | [Origin lifetime](vfs.md#current-directories-and-synchronous-children), [output rules](../abi/kos/syscall.h) |
| `16h` | `WAIT` | Slot byte, u32 generation or sequence, operation byte | A collected child returns its entire 16-bit status in HL. | [Process operations](#process-operations) |
| `20h` | `XMEM_ALLOC` | `{size:u16, flags:u16}` | `HL` = object handle | [Objects and allocation](memory.md#object-and-view-admission) |
| `21h` | `XMEM_FREE` | `{handle:u16}` | `HL` = 0 | [Object and view lifetimes](memory.md#changing-visibility), [acquired pages](memory.md#whole-page-publication) |
| `22h` | `XMEM_READ` | `{handle:u16, offset:u16, buffer:u16, length:u16, offset_high:u8, reserved:u8}` | HL = bytes moved | [Copying object data](memory.md#allocating-storage-versus-displaying-storage), [copy windows](memory.md#copy-windows-accessing-two-physical-pages-without-moving-the-cpu) |
| `23h` | `XMEM_WRITE` | as `XMEM_READ` | `HL` = bytes moved | [Copying object data](memory.md#allocating-storage-versus-displaying-storage), [copy windows](memory.md#copy-windows-accessing-two-physical-pages-without-moving-the-cpu) |
| `24h` | `XMEM_INFO` | `{handle:u16, buffer:u16}` | 8-byte record at `buffer` | [Returned record](#returned-records), [object sizes](memory.md#object-and-view-admission) |
| `25h` | `XMEM_NAME` | `{op:u8, reserved:u8, name:u16, source:u16}` | PUBLISH and WITHDRAW: `HL` = 0. OPEN: `HL` = object handle | [Publication request](#publication-request), [whole-page publication](memory.md#whole-page-publication) |
| `26h` | `SEG_INFO` | `{segment:u8, reserved:u8, buffer:u16}` | 12-byte segment record at buffer | [Returned record](#returned-records), [segment records](exe-format.md#header-and-segment-records) |
| `27h` | Reserved | — | `ENOSYS` | Unassigned; returns `ENOSYS`. |
| `28h–2Dh` | Diagnostics | See diagnostic records below | Selector-specific | [Diagnostic calls](#diagnostic-records), [monitor](monitor.md#command-reference) |
| `2Eh` | `VIEW_PREPARE` | `{handle:u16, offset:u16, offset_high:u8, zone:u8, length:u16, address:u16 out, span:u16 out}` | `HL` = view id | [Preparing views](memory.md#allocating-storage-versus-displaying-storage), [offset and span example](memory.md#example-streaming-a-range-that-starts-mid-page) |
| `2Fh` | `VIEW_RELEASE` | `{view:u8, reserved:u8}` | `HL` = 0 | [View lifetimes](memory.md#changing-visibility) |

### Publication request

`XMEM_NAME` (`KOS_SYSCALL_XMEM_NAME`, packed layout `struct kos_xmem_name_args` in [abi/kos/xmem.h](../abi/kos/xmem.h)) selects its operation in the block. `name` is the address of a NUL-terminated string of one to eight ASCII letters, digits, underscores or dots. Letters compare without case. The string must lie in `0100h–DFFFh` and may be in an open view. The kernel reads at most nine bytes and never truncates. The reserved byte is zero.

| `op` | `source` | Success in HL | Effect |
|---|---|---|---|
| 1 PUBLISH | Caller's runtime object of exactly 8,192 bytes, not UNITS | 0 | Names the object's page |
| 2 OPEN | 0 | Positive handle | Adds one acquisition for the caller |
| 3 WITHDRAW | Object published under this name | 0 | Removes the name |

Repeated OPEN returns the same handle while the caller holds the publication. Each successful OPEN requires one successful `XMEM_FREE`. On `EBUSY`, close the open views and retry with the same handle. Errors are tested in this order, after the checks common to the XMEM calls. A refusal changes nothing.

| Error | Condition |
|---|---|
| `EINVAL` | Block not wholly in `0100h–1FFFh` |
| `EBUSY` | Called from an event handler |
| `EINVAL` | Unknown operation, nonzero reserved byte or invalid name |
| `EINVAL` | Source is unknown, foreign or not eligible, or nonzero for OPEN |
| `EEXIST` | PUBLISH: the name is in use |
| `ENOSPC` | OPEN: the caller already holds 255 acquisitions of this page or the first acquisition cannot obtain a local slot and backing |
| `EINVAL` | WITHDRAW: the name belongs to another object |
| `ENOENT` | OPEN, WITHDRAW: no such name |
| `EBUSY` | PUBLISH: the source has a publication, or a withdrawn one still has acquisitions |
| `ENOSPC` | PUBLISH: all 16 publication slots are occupied |

Inconsistent kernel records also give `EINVAL`.

### Diagnostic records

Diagnostic memory access uses the caller's current logical map, including active views. It does not select an arbitrary physical page or a second address space.

| Selector | Argument at HL | Result | Details |
|---|---|---| --- |
| 28h MEM_READ | address:u16 | Byte in HL, addresses 0000h–DFFFh | [Memory inspection](monitor.md#inspection-ranges) |
| 29h MEM_WRITE | address:u16, value:u8 | Write one byte, addresses 0100h–DFFFh | [Memory inspection](monitor.md#inspection-ranges) |
| 2Ah IO_IN | port:u8 | Byte in HL, ports 10h–FFh | [I/O checks and effects](monitor.md#command-refusals-and-port-effects) |
| 2Bh IO_OUT | port:u8, value:u8 | Write one byte to an admitted port | [I/O checks and effects](monitor.md#command-refusals-and-port-effects) |
| 2Dh SYSTEM_INFO | Writable 9-byte record | size:u8, abi:u8, common_base:u16, irq_unexpected:u16, irq_unclaimed:u16, irq_last_source:u8 | [Monitor information](monitor.md#command-reference), [record meaning](#diagnostic-records) |

Memory addresses resolve through the caller’s current map, including active DATA views. Selector `2Ch` is unassigned and returns `ENOSYS`.

SYSTEM_INFO returns size 9 and the EXE ABI that the loader accepts. It reports the common base and an atomic snapshot of IRQ counters and the last source.

### Returned records

Records are packed, in the field order shown, with little-endian multibyte values. The byte total is the output record size, not necessarily the value returned in HL; the selector table gives that result separately.

| Call | Returned record | Total |
|---|---|---:|
| GETINFO | `{size:u8, abi:u8, pid:u8, page0:u8, flags:u16}` | 6 bytes |
| RT_INFO | `{region_base:u16, region_size:u16, held:u8, reserved:u8[3]}` | 8 bytes |
| XMEM_INFO | `{requested:u16, allocated:u16, flags:u16, type:u8, reserved:u8}` | 8 bytes |
| SEG_INFO | `{size:u16, kind:u8, state:u8, handle:u16, zone:u8, view:u8, base:u16, flags:u16}` | 12 bytes |
| SYSTEM_INFO | `{size:u8, abi:u8, common_base:u16, irq_unexpected:u16, irq_unclaimed:u16, irq_last_source:u8}` | 9 bytes |

GETINFO's `page0` field holds the physical low-page identity; flag bit zero identifies the kernel launcher as parent. RT_INFO's `held` is 0 when free, 1 for the caller and 2 for another owner; its reserved bytes are zero.

XMEM_INFO reports sizes in pages for UNITS allocations. Its type is 1 for a runtime object, published or not, 2 for a loader segment and 3 for a handle acquired by XMEM_NAME OPEN. In SEG_INFO, an unbound DATA blob has zero zone and base, while a CODE row identifies the loader-prepared view. SYSTEM_INFO's fields are described under [diagnostic records](#diagnostic-records).

### RST 28h view and activation gate

| H | Input | Success in HL | Details |
|---|---|---| --- |
| 1 OPEN | L = prepared DATA view | 0 | [Opening DATA views](memory.md#allocating-storage-versus-displaying-storage) |
| 2 CLOSE | L = top DATA view | 0 | [Restoring the preceding view](memory.md#changing-visibility) |
| 3 ENTER | L = pinned CODE descriptor | New activation cookie | [CODE activation](memory.md#executable-views) |
| 4 LEAVE | L = top activation cookie | 0 | [Returning from CODE](memory.md#executable-views) |
| 5 REPLACE | L = incoming DATA view, E = outgoing top | 0 | [Replacing the top view](memory.md#changing-visibility) |

Success clears carry. Refusal sets carry and A gives errno. IX, IY, the alternate registers and interrupt state are preserved. AF, BC, DE and HL are scratch/result registers. Dead or foreign identities, invalid operations and attempts to close a closed DATA view return EINVAL. OPEN of an already open view or CLOSE of an open view below the top returns EBUSY. CODE activations nest even on the same descriptor. Exhausting the activation pool returns ENOSPC. Event handlers may open their own DATA views but cannot close pre-handler views or enter or leave CODE activations. An unsuccessful operation leaves the previously visible top intact.

## Address windows and startup data

A complete ordinary syscall block lies in `0100h–1FFFh`; normal caller buffers, including a channel call's buffer, lie in `0100h–DFFFh` without wrap. Specific zero-length paths can bypass buffer validation; a generic zero-length predicate still requires a valid start. Strings use counted non-NUL path bytes (1–127), with a terminator appended only after a successful copy. `XMEM_NAME` takes a NUL-terminated name instead.

Startup at `0080h` is [process ABI data](../abi/kos/process.h). Program low stubs occupy `0000h–00FFh`; executable load base is `0100h`. Multibyte records are little-endian and follow the target's packed SDCC layout assertions; host consumers decode wire bytes rather than assuming host structure padding.

### Entry into a process

HL points at 0080h. Byte 0 is version 1, byte 1 is the raw tail length (0–123), and byte 2 begins the tail followed by NUL. Bytes 00FEh and 00FFh hold the standard output and input channel handles, or 0 where the parent established none. An empty tail still gets a valid block. The loader supplies a return trap on the permanent stack. Returning directly to that trap reports EFAULT. Use EXIT to return an application status. Copy low startup bytes into ordinary caller storage before naming them as a syscall buffer.

The [page-zero ABI](../abi/kos/process.h) also reserves two private 12-byte spans below the NMI vector. START copies a user launcher's outgoing bytes at 0050h to its child's incoming span at 0040h. The loader clears every new outgoing span and both spans for a kernel launch. It never interprets the bytes. This leaves the full argument tail and both standard channels independent of the [SDK invitation](sdk.md#cooperative-launch).

### Startup is a separate ABI boundary

The loader supplies a new program with a permanent stack, an entry point and a startup block containing its raw argument tail. It does not call the program's C main as if it were a linked nucleus function. The SDK startup code interprets that block and establishes the C application environment before transferring control to the application's entry routine.

Returning into the loader trap reports EFAULT. EXIT releases the application and publishes its 16-bit result for its direct parent. The root launcher receives the root result after all surviving applications have drained.

## Entry, dispatch and return

After the CPU pushes the RST return PC, the gate captures SP without further pushes, moves to its common gate stack, saves preserved registers, captures the exact caller map and selects system context. The dispatcher runs with the caller's saved interrupt state. Return masks IRQs before using saved crossing state, restores registers/map before caller SP, offers event delivery and rebuilds the result. The ordinary enabled path ends with EI/RET.

RST 28h accepts the DATA open/close/replace and CODE enter/leave operations documented in [XMEM](../abi/kos/xmem.h). It preserves permanent execution/stack and changes only the selected zone through the fixed map body. It does not allocate a prepared descriptor.

### Process operations

The [process constants](../abi/kos/process.h) and [packed requests](../abi/kos/syscall.h) define START and WAIT. The entire 13-byte START block must be writable in the low window. An optional KOS_START_EXTENT pointer selects eight readable bytes in the caller's current map, a u32 base and u32 length. The ordinary request ignores this pointer. Flags select inherited (zero), interactive (1) or background (2) service, exclusive execution (4), foreground custody (8), explicit channels (16), and bounded loading (32). The two route modes are mutually exclusive. No route bits means both startup handles are zero.

START commits resources and a child identity before the child finishes [loading](exe-format.md#admission-and-loading). Keep the source unchanged throughout starting. A loading child is subject to the ordinary scheduling and exclusion rules.

WAIT operations 0 and 1 block or poll for a specific child. If loading failed after admission, either operation consumes the result once with carry set, A = `KOS_ELOAD` and HL = 0. This also applies when the caller was already waiting. A complete result is collected once, with carry clear and every status bit preserved, including FFFFh. An incomplete poll reports EAGAIN, or EHELD when only a blocking wait can admit the child. A foreign child is invalid and a stale identity reports ESTALE. OBSERVE (4) returns the caller's slot and notification sequence. SIGNAL (2) waits for that sequence to change. INPUT (3) also wakes for input readiness or the slow retry. NOTIFY (5) uses an actual target identity, not an observation token. YIELD (6) offers the current turn to another eligible process. KILL (12) takes a full target identity and [ends that program and all living programs below it](architecture.md#ending-another-program). Success means that they are marked. Each retires at its next turn with status 137. It reports ESTALE for a finished target, EHELD for one never admitted, EBUSY if the active exclusive chain is affected and ENOTSUP for the root. SELF (13) writes the caller's own identity into the block. ALIVE (14) takes a full identity and returns 1 while that process exists, loading and held ones included, and 0 once it has ended or if the identity is old. A slot above 31 is EINVAL. NOTIFY_MASK (15) and WAIT_MASK (16) are described under [reasons](#notification-reasons).

To wait on input and job completion together, observe the sequence before collecting jobs. If no work is pending, submit INPUT with the saved observation. The check and arm run in one kernel visit. A concurrent completion either changes the comparison or wakes an armed waiter. Recheck the predicates after every wake. Valid EVENT_RETURN resumes or redelivers through its retained event frame.

The SDK's additional waits use the same six-byte block in foreground and background jobs. All epoch arithmetic wraps at 32 bits.

| Observe operation | Arm operation | Predicate |
|---|---|---|
| OBSERVE (4) | SIGNAL (2), INPUT (3) | A notification or child completion advances the sequence. INPUT adds standard input and the keyboard retry. |
| WATCH_KEYS (10) | KEYS (7) | Sum of notification sequence and delivered callback count. Also wakes on keyboard readiness or the keyboard retry. |
| WATCH_KEYS (10) | POINTER (8) | KEYS plus the selected mouse. At level 77 an empty healthy retry restores the mask without returning to the caller. Earlier firmware polls every three ticks while the mouse is in use, and every ten after about half a second without motion or a held button. |
| WATCH_EVENTS (11) | EVENTS (9) | Delivered callback count alone. A live subscription is required. No channel or periodic wake. |

INPUT and KEYS use a 64-tick retry on healthy keyboards. After a HID failure, during backoff or without a probeable route, they use 16 ticks. A ready level can wake a caller at the next safe 6.4 ms sample. The retry only makes it eligible to run. See [input buffering and polling policy](devices.md#input-buffering-and-polling-policy).

WATCH writes the slot and epoch before returning. Keep the observed epoch while testing application state. KEYS and POINTER take zero in the slot byte for standard input or a live direct keyboard channel tag. The kernel validates the owner's tag and HID endpoint before sleeping. EVENTS ignores the slot. A changed epoch returns success immediately, even when a single callback has already consumed the pending count on WATCH's own return. Use a fresh token for each iteration and keep the check shorter than 2^32 relevant changes.

KEYS, POINTER and EVENTS require enabled interrupts and a caller outside an active callback (EBUSY). EVENTS without a subscription fails with ENOENT. All waits return hints and leave device data for the caller to read. EVENT_RETURN preserves the interrupted result and prevents nested callback delivery.

### Notification reasons

Each process has one byte of latched reasons. The [bits and limits](../abi/kos/process.h) are public. NOTIFY_MASK sets any of the high four bits of a full target identity, using a seven-byte block with the bits after the operation. WAIT_MASK uses an eight-byte block: input tag, selection, 16-bit ticks, flags, operation at offset 5 and a zero reserved word. It returns all selected reasons in HL and clears exactly those. Ticks of zero look once, 1 to 7FFFh limit the sleep in 6.4 ms ticks, and FFFFh sleeps without a limit. Other values are EINVAL.

- CHILD (02h) is set in the parent when a child ends. Collecting the status leaves the bit alone.
- INPUT (01h) is a hint sampled from the KEYS or POINTER route and is never latched. A recovery deadline or a poll of a route without a readiness probe also reports it, so accept an empty read.
- DEATH (04h) is set in every process when any process ends, after its resources are released. Test each identity you know with ALIVE. A parent that selects CHILD too gets both together.
- TIMEOUT (08h) reports a limit that passed, with any other reason that is ready. It cannot be selected and is never latched. An empty selection with a limit is a plain sleep, without one it is EINVAL. The limit stands still while an exclusive chain parks the process.
- Check and arm run in one kernel visit, so no token is needed. A reason that arrives after the wake stays for the next call.
- A device callback does not end WAIT_MASK. It has no epoch, and a flag set by a handler before arming would be missed. Use the token waits for that.
- NOTIFY and NOTIFY_MASK do not affect each other's waiters.
- With INPUT the KEYS and POINTER admission rules apply, including EBUSY. A bad selection, flag, reserved word or unused input tag gives EINVAL before any change.

### Worked crossing: reading into a DATA view from a CODE segment

Consider a program whose CODE zone currently exposes a loaded decoder and whose DATA zone exposes part of an image object. The decoder issues a file read into a DATA-zone pointer. Its SDK wrapper loads the register message: the FILE handle in A, READ in B, the destination in IX and an OUT buffer word in IY. At entry the logical addresses of both the decoder and the image depend on active views.

```mermaid
flowchart TB
    Entry["1. RST 20h in the process map<br/>CODE and DATA views active<br/>CPU pushes PC on the permanent process stack"]
    Entry --> Gate["2. Common entry<br/>Save SP, move to the common gate stack<br/>Select the system bank; the working bank keeps the map"]
    Gate --> Check["3. Fixed dispatcher<br/>Handle row, generation and owner<br/>Capture the buffer's two physical pages"]
    Check --> Dispatch["4. Provider runs the FILE READ<br/>Copies to the token's buffer<br/>through a borrowed data window"]
    Dispatch --> Restore["5. Common return code<br/>Select the working bank again"]
    Restore --> Resume["6. Resume the process<br/>Restore original SP and PC"]
```

At step 2 the gate does not lend the process's page zero or rewrite any working entry; selecting the system bank leaves the working bank, with its CODE and DATA entries, intact. At step 3 the destination pointer is interpreted once, through the working entries for its logical page and the next, even though the physical pages visible at that logical address in the system context are different. At step 4 the provider names the buffer by its request token, never by the caller's pointer, and the copy service maps each captured page into a borrowed window.

At step 5 the working bank is selected again, so the return PC and the data just read are seen through the same CODE and DATA entries as before the call. SP is restored only after that selection, so its backing is the caller's.

If an eligible deferred event is delivered during return, it uses the retained foreground context and permanent event path. Event-scoped mapping restrictions prevent the handler from dismantling the interrupted CODE activation or its previously opened DATA views. When the event returns, the original computation can continue.

## Interrupt state and permanent storage

Argument blocks, marshaling scratch, event trampolines and stack must remain permanently mapped. Shared SDK requests are serialized; event entry saves the designated low-data region rather than making every library reentrant. Callback code must obey its own residency rules.

The [sampling sequence in `kos_syscall_entry`](../kernel/syscall/entry.asm) handles the `LD A,I` behaviour described in its adjacent comment: an IRQ accepted immediately after the instruction can leave its P/V result clear even though interrupts were enabled. After the handler's EI/RETI, a repeated read can observe the enabled state. The gate samples up to three times, stopping at the first P/V-set result; if neither of the first two is set, it uses the third. It then executes DI and saves the sampled state. This is a retry sequence, not a majority vote.

NMI remains possible during DI regions and must not remap. Do not derive a whole-call stack bound from the gate reservation.

### Preserving the interrupt state is part of the ABI

A caller may enter with maskable interrupts enabled or disabled. The gate needs to perform sensitive state transitions without allowing an ordinary IRQ to observe an unusable stack or incomplete context. The dispatcher must nevertheless operate under the saved caller state, rather than silently enabling interrupts for callers that entered with them disabled or extending a short critical section through all provider work.

The return contract includes the saved IFF state as well as SP, preserved registers and mapping. The exact sampling and final instruction sequence matter because a Z80 can take an interrupt at a boundary between instructions. NMI is a separate case: it cannot be suppressed by the gate's DI sequence. The common-resident RT path must therefore obey the constraints on mapping and stack use explained in the [memory chapter](memory.md#reachability-during-interruptions).

An SDK event callback is not an independent thread with its own full copy of the process's scratch state. Its designated marshaling backup allows the boundary to preserve certain interrupted requests, but does not make unrelated library singletons, file cursors or device streams generally reentrant.

## Error channels

errno, signed provider status and internal `EXE_EXEC_ERR_*` loader codes are distinct namespaces. SDK wrappers can collapse or narrow values as their source contracts state. A negative result can follow partial buffer or device effects; cleanup failures are often discarded.

Diagnostic public constants and monitor guards do not all describe the implementation's narrower accepted ranges. [Monitor](monitor.md#command-refusals-and-port-effects) documents this discrepancy. Raw code is privileged enough to issue I/O; these checks are not memory protection against hostile programs.

### errno values

| value | name | meaning |
|---|---|---|
| `01h` | `KOS_ENOSYS` | no such syscall |
| `02h` | `KOS_EINVAL` | invalid argument, handle or descriptor |
| `03h` | `KOS_ENODEV` | no device, or no media |
| `04h` | `KOS_EBUSY` | busy, owned, or a limit on nesting |
| `05h` | `KOS_ENOENT` | not found |
| `06h` | `KOS_ENOSPC` | out of space, memory or table entries |
| `07h` | `KOS_ENOTSUP` | not supported by this object |
| `08h` | `KOS_ETIMEDOUT` | a bounded wait expired |
| `09h` | `KOS_EAGAIN` | nothing available yet |
| `0Ah` | `KOS_EIO` | corrupt, truncated or failed I/O |
| `0Bh` | `KOS_EINIT` | initialization refused |
| `0Ch` | `KOS_EFAULT` | a process fault (bad block at exit, raw return) |
| `10h` | `KOS_EEXIST` | already exists |
| `11h` | `KOS_ENOTDIR` | not a directory |
| `12h` | `KOS_EISDIR` | is a directory |
| `13h` | `KOS_ENOTEMPTY` | directory not empty |
| `14h` | `KOS_EROFS` | read-only |
| `15h` | `KOS_ESTALE` | stale object identity |
| `16h` | `KOS_EXDEV` | across providers |
| `17h` | `KOS_EMFILE` | handle table or open-file limit reached |
| `18h` | `KOS_EBOARD` | START for another CPU board |
| `19h` | `KOS_EHELD` | Direct child requires admission by blocking WAIT |
| `1Ah` | `KOS_EABI` | Incompatible executable ABI |
| `1Bh` | `KOS_ELOAD` | WAIT consumed a child that failed during loading |

### Handling a refusal

START reports EINVAL for malformed blocks, tails and images, EBOARD for a mismatched board, ENOENT for an absent source and ENOSPC for exhausted backing. A conflicting exclusive launch or channel loan reports EBUSY. So does every START after the root program has ended. Check carry before interpreting a WAIT result. A malformed EXIT block terminates its caller with EFAULT.

For a channel call, check carry before the reply. A stale handle, a buffer outside `0100h–DFFFh` or in a closed zone, a zero or oversized length, a buffer word without a direction or with the forward bit set refuse with carry and EINVAL before dispatch; an absent endpoint, a busy non-reentrant endpoint or a full call depth refuse with ENODEV, EBUSY or ENOSPC. A buffer the operation cannot use (the wrong direction or too short) and a provider I/O error surface as a negative HL. Check the result before consuming reply words or assuming the provider filled an OUT buffer.

## Buffer and nesting bounds

A channel call names at most one buffer, of 1–4096 bytes. Calls nest four deep: a provider may call another endpoint, and forward a sub-range of its own buffer, while the depth lasts. Use the public source contract for each operation's smaller limit. No copied timing table is an ABI guarantee.

## Implementation locator

| Source | Boundary |
|---|---|
| [Gate](../kernel/syscall/entry.asm) | Register, SP, map and IFF restoration |
| [Dispatcher/range checks](../kernel/syscall.c) | Selector and argument validation |
| [Bind and release](../kernel/syscall/object.c), [SDK bindings](../user/sdk/src/ipc.c) | Channel handles |
| [Channel gate and dispatcher](../kernel/ipc/ipc_call.asm) | RST 20h, handle and buffer checks, nested calls, the copy services |
| [SDK channel call](../user/sdk/src/ipcgate.asm) | `kos_call`: structural versus signed result channels |
| [View entry](../kernel/memory/view_ops.asm) | RST 28h transitions |
| [Event trampoline](../user/sdk/src/event_entry.asm) | Handler marshaling backup and return |

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [SDK](sdk.md) · [EXE](exe-format.md) · [Devices](devices.md) · [Namespace](vfs.md)
