# Native register ABI

## The assembly interface

This is the assembly-facing register/crossing reference for native programs. [Public ABI headers](../abi/kos/syscall.h) own selectors and packed records; SDK headers own C signatures. The C compiler's private calling convention is not the syscall ABI.

The ABI is the point at which an independently built program asks the operating system to perform an operation. Its definition must remain meaningful even when the caller and nucleus were compiled with different internal layouts. It describes the selector, registers, byte layout of arguments, result convention and state that survives the crossing. In contrast, an ordinary SDCC function call depends on the compiler's convention for passing parameters, saving registers and returning values.

An SDK function is the bridge between those two contracts. It can accept ordinary C arguments, construct a packed native request, invoke the register ABI and translate the result back to the C interface. An assembly program can construct the same request without using the C wrapper. Neither program needs to know the nucleus's link address, internal C signature or current cold-set placement.

The Z80's RST instruction is useful for such a boundary because its entry address is fixed. KonaOS installs a low-page trampoline in each executable context rather than requiring the nucleus to occupy the application's ordinary address space. The native ABI is thus independent of the physical pages that contain either computation.

## Why there are two RST entry points

KonaOS has one general syscall entry, **RST 30h**, and a smaller, specialized mapping entry, **RST 28h**. Both enter nucleus code through fixed Z80 vectors, but they do different jobs.

| Entry | Job | Arguments and execution |
|---|---|---|
| `RST 30h` | General services: files, devices, processes, allocation and preparation or release of view descriptors. | A selects the service; most calls use a packed argument block in low memory. The dispatcher can call cold nucleus code and drivers, running with the caller's saved interrupt state. |
| `RST 28h` | Change visibility using prepared DATA views or enter/leave a CODE segment. | H selects the operation; L carries a view id or activation cookie, with E also used by REPLACE. A short fixed-code path changes the selected zone with maskable interrupts disabled, then restores the caller's interrupt state. |

The split keeps repeated mapping operations small. Preparing a view involves checking an object range, finding its backing pages and allocating a descriptor. That work belongs on the general syscall path. Opening the prepared view only needs to check its identity and current use, save the preceding view and install the zone's pages. It does not need an argument block, a provider call or another pass through the general dispatcher. CODE ENTER similarly uses a prepared descriptor, while taking an activation slot to remember where to return.

For example, a program allocates an XMEM object and prepares a DATA view through `RST 30h`. It can then OPEN the view, process its bytes and CLOSE it through `RST 28h`, repeating that sequence without preparing the same view again. The loader prepares CODE descriptors; permanent SDK veneers use `RST 28h` to enter and leave them around calls between segments.

There is also a difference in the return path. An ordinary `RST 30h` call restores the exact working map it found on entry. A successful `RST 28h` operation deliberately returns with the selected zone changed; closing a view or leaving an activation restores its predecessor. The code finishing the transition and the process stack must therefore stay outside the replaceable zones. A failed mapping operation leaves the visible map unchanged.

The two entries have different register-preservation rules, listed below. `RST 28h` still checks ownership, nesting and descriptor validity; it is a compact mapping interface, not unchecked access to the DAT.

## System entry from a working map

RST 30h transfers from a working process map through common code to the system context. The gate lends the process's page zero at system entry 0 so low argument blocks stay visible. The working identity is the physical page number of the process's low page; its complete mapping is the eight-entry working image. [Memory](memory.md) explains the DAT contexts and pages.

### Why syscall records live in low memory

A system call changes the logical-to-physical map. If the dispatcher tried to follow an arbitrary C pointer after switching contexts, that pointer could refer to nucleus or driver memory instead of the application bytes. KonaOS reserves a stable crossing convention: the request record lies in the ordinary caller's low page, and the gate lends that page to the system context. The record's logical address remains useful during dispatch.

A larger buffer named by the record need not occupy this low page. Its meaning is recovered from the map captured on entry. The distinction allows a small stable request record to describe data located in a higher primary page or an active DATA zone. Provider-facing descriptors express the resulting bounded physical access without passing a raw process pointer into the driver domain.

The low vectors and startup block are not ordinary syscall scratch. Use the admitted argument and buffer ranges listed below. These are architectural requirements for the crossing, not merely SDK implementation preferences.

## Gate and dispatcher

The common gate saves/restores crossing state. The fixed dispatcher validates selectors and enters cold implementations through fixed veneers. Namespace/IPC routing produces typed provider results. SDK wrappers marshal into serialized low data and translate carried errors into their documented C return values.

The gate has to preserve an interrupted computation while another execution environment uses the same CPU. Its tasks are more extensive than saving registers in a conventional subroutine: it must retain the return address, preserve the actual mapping, choose a stack that remains accessible, establish the nucleus's mapping and reconstruct the caller's context when the operation ends.

Dispatch takes place in fixed nucleus code, so it can select cold code or a driver domain when needed. A syscall's selector determines the operation; a CALL request then identifies a typed object and protocol operation. Those are two separate dispatch levels. The syscall itself does not need a selector for every operation offered by every device.

## Registers and results

| Boundary | Contract |
|---|---|
| RST 30h input | A = selector; HL = argument-block logical address where required |
| Carried error | Carry set, A = native errno |
| Successful gate result | Carry clear, HL = primary result; CALL primary result is signed and may be negative |
| Preserved on ordinary returning syscall path | BC, DE, IX, IY, caller SP, exact working map and saved IFF state |
| Unspecified/result state | AF/HL are result state; other flags and alternate registers have no general syscall guarantee |

[Syscall](../abi/kos/syscall.h), [object/namespace](../abi/kos/object.h), [XMEM/view/personality](../abi/kos/xmem.h), [RT](../abi/kos/rt.h), [diagnostic](../abi/kos/diag.h) and [segment](../abi/kos/seg.h) headers own the full selector/argument inventory. Unknown selectors produce `ENOSYS`; reserved XMEM mapping selectors refuse rather than implementing a second map model.

Nonreturning lifecycle operations and event transfer use their own continuation/frame paths rather than the ordinary return row.

CALL's [32-byte frame](../abi/kos/ipc.h) has a six-byte prefix, 24-byte payload and signed status at frame offset 30. Its 44-byte argument block has the frame at offset 10 and a separate status at offset 42. Completed endpoint calls write frame status; CALL separately writes block status. Early refusal can retain either incoming value. Carry clear is not a promise that a provider returned nonnegative status.

### Interpreting the result of a service request

There are two questions after CALL: did the native crossing and request dispatch succeed, and what did the provider report about its operation? A malformed argument record or invalid handle may prevent the system from reaching the endpoint. A valid, dispatched READ can still return a negative I/O error from the provider. These cases must not be treated as interchangeable.

```mermaid
flowchart TB
    Entry["RST 30h returns"] --> Carry{"Carry set?"}
    Carry -->|Yes| Error["Native errno in A<br/>Provider output is not a completed result"]
    Carry -->|No| Result["HL contains the primary result"]
    Result --> Call["For CALL: interpret HL as signed provider status"]
    Call --> Sign{"Negative?"}
    Sign -->|Yes| ProtocolError["Protocol error"]
    Sign -->|No| Success["Operation-specific result"]
```

CALL also has status fields in its frame and enclosing argument block. An early refusal may leave incoming bytes unchanged, so a wrapper cannot blindly examine an old payload or status value before interpreting the actual result. For a read, a positive count is progress, not necessarily the full request. For a failed device write, a negative status does not certify that no earlier bytes were emitted.

This distinction lets one native gate carry many protocol vocabularies while retaining a consistent structural failure convention. The exact binary records follow.

### RST 30h selector inventory

Fields are listed in increasing address order. The widths are in bits. A field of type u16 used as a pointer is a logical address in the caller's map. Set reserved fields to zero. Unless a row says otherwise, its HL result is the carry-clear result; refusals use carry set with native errno in A. Only CALL interprets its primary result as a signed provider status.

| number | name | block (in) | result | Details |
|---|---|---|---| --- |
| `00h` | `EXIT` | `{status:u16}` | does not return | [Process exit](architecture.md#5-from-shell-to-child-and-back) |
| `04h` | `GETINFO` | Writable 6-byte record at the input HL address | `HL` = 6 bytes written | [Returned record](#returned-records), [process identity](memory.md#working-images-and-stack-reservations) |
| `05h` | `EXEC` | `{path:u16, length:u16, args:u16, args_length:u16}` | Carry clear: `HL` = the child's 16-bit exit status, not signed provider status. Refusal: carry set, A = errno. | [Loading an EXE](exe-format.md#admission-and-loading), [parent and child](architecture.md#5-from-shell-to-child-and-back) |
| `06h` | `BIND` | `{path:u16, length:u16, flags:u16, type:u8 out, reserved:u8}` | `HL` = handle; `type` written | [Paths and bindings](vfs.md#paths-and-bindings) |
| `07h` | `CALL` | `{handle:u8, op:u8, flags:u8, frame_length:u8, buffer:u16, length:u16, direction:u8, reserved:u8, frame:32 bytes, status:i16}` | `HL` = the protocol status | [IPC and endpoints](devices.md#calling-into-the-domain), [file operations](filesystem.md#transfer-semantics) |
| `08h` | `UNBIND` | `{handle:u8}` | `HL` = 0 | [Releasing bindings](vfs.md#from-bind-to-exit) |
| `09h` | `NS_ENUM` | `{path:u16, length:u16, cookie:u16 in/out, out:u16, out_size:u16, count:u16 out}` | `HL` = entries written | [Enumeration](vfs.md#resolving-a-relative-name) |
| `0Ah` | `CHDIR` | `{path:u16, length:u16}` | `HL` = 0 | [Current directories](vfs.md#current-directories-and-synchronous-children) |
| `0Bh` | `GETCWD` | `{buffer:u16, length:u16}` | `HL` = length without the NUL | [Current directories](vfs.md#current-directories-and-synchronous-children) |
| `0Ch` | `REBOOT` | none | External reset does not return. Missing IOC gives ENODEV, an RT conflict gives EBUSY, and a returning reset attempt gives EIO. | [Reboot](boot.md#power-on-reboot-and-returning-to-the-console) |
| `0Dh` | `NOTIFY` | `{handle:u8, reserved:u8, handler:u16, trampoline:u16}` | `HL` = 0 | [Event delivery](architecture.md#10-interrupts-events-and-real-time-nmi), [timer notifications](devices.md#timer-notifications-and-real-time-sample-deadlines) |
| `0Eh` | `EVENT_RETURN` | none | Resumes retained event frame. Invalid call returns `EINVAL` | [Event return](architecture.md#10-interrupts-events-and-real-time-nmi), [permanent storage](#interrupt-state-and-permanent-storage) |
| `0Fh` | `PERSONALITY` | `{list:u16, count:u8, reserved:u8, entry:u16}` | Accepted takeover does not return. Each of the eight list records is `{handle:u16, page:u8, reserved:u8}`. | [Takeover request](personalities.md#admission-record), [handoff](personalities.md#the-irreversible-handoff) |
| `10h` | `RT_REGISTER` | `{handler:u16}` | Carry clear: `HL` = 0. Carry set: A = `KOS_EINVAL` for an invalid block or handler outside the RT region; A = `KOS_EBUSY` if another process owns the route. | [RT ownership and NMI](architecture.md#10-interrupts-events-and-real-time-nmi), [PCM region](snd-sdk.md#pcm-common-region) |
| `11h` | `RT_RELEASE` | none | Carry clear: `HL` = 0, including when the caller owns nothing. Leaves another owner unchanged; does not stop the clock. No operation-specific error. | [RT release](snd-sdk.md#stopping-playback-is-an-ownership-transition) |
| `12h` | `RT_INFO` | `{buffer:u16}` | Carry clear: `HL` = 0 and an 8-byte record at `buffer`. Carry set: A = `EINVAL` for an invalid block/output range, or `EFAULT` if the copy fails. | [Returned record](#returned-records), [PCM region](snd-sdk.md#pcm-common-region) |
| `20h` | `XMEM_ALLOC` | `{size:u16, flags:u16}` | `HL` = object handle | [Objects and allocation](memory.md#object-and-view-admission) |
| `21h` | `XMEM_FREE` | `{handle:u16}` | `HL` = 0 | [Object and view lifetimes](memory.md#changing-visibility) |
| `22h` | `XMEM_READ` | `{handle:u16, offset:u16, buffer:u16, length:u16, offset_high:u8, reserved:u8}` | HL = bytes moved | [Copying object data](memory.md#allocating-storage-versus-displaying-storage), [copy windows](memory.md#copy-windows-accessing-two-physical-pages-without-moving-the-cpu) |
| `23h` | `XMEM_WRITE` | as `XMEM_READ` | `HL` = bytes moved | [Copying object data](memory.md#allocating-storage-versus-displaying-storage), [copy windows](memory.md#copy-windows-accessing-two-physical-pages-without-moving-the-cpu) |
| `24h` | `XMEM_INFO` | `{handle:u16, buffer:u16}` | 8-byte record at `buffer` | [Returned record](#returned-records), [object sizes](memory.md#object-and-view-admission) |
| `25h` | Reserved | — | `ENOSYS` | Unassigned; returns `ENOSYS`. |
| `26h` | `SEG_INFO` | `{segment:u8, reserved:u8, buffer:u16}` | 12-byte segment record at buffer | [Returned record](#returned-records), [segment records](exe-format.md#header-and-segment-records) |
| `27h` | Reserved | — | `ENOSYS` | Unassigned; returns `ENOSYS`. |
| `28h–2Dh` | Diagnostics | See diagnostic records below | Selector-specific | [Diagnostic calls](#diagnostic-records), [monitor](monitor.md#command-reference) |
| `2Eh` | `VIEW_PREPARE` | `{handle:u16, offset:u16, offset_high:u8, zone:u8, length:u16, address:u16 out, span:u16 out}` | `HL` = view id | [Preparing views](memory.md#allocating-storage-versus-displaying-storage), [offset and span example](memory.md#example-streaming-a-range-that-starts-mid-page) |
| `2Fh` | `VIEW_RELEASE` | `{view:u8, reserved:u8}` | `HL` = 0 | [View lifetimes](memory.md#changing-visibility) |

### Diagnostic records

Diagnostic memory access uses the caller's current logical map, including active views. It does not select an arbitrary physical page or a second address space. The public records still name their first byte `bank`; **set it to zero**. The table keeps the exact names from [diag.h](../abi/kos/diag.h) so they can be matched to C declarations and assembly offsets.

| Selector | Argument at HL | Result | Details |
|---|---|---| --- |
| 28h MEM_READ | bank:u8 = 0, reserved:u8 = 0, address:u16 | Byte in HL, addresses 0000h–DFFFh | [Memory inspection](monitor.md#inspection-ranges) |
| 29h MEM_WRITE | bank:u8 = 0, value:u8, address:u16 | Write one byte, addresses 0100h–DFFFh | [Memory inspection](monitor.md#inspection-ranges) |
| 2Ah IO_IN | port:u8 | Byte in HL, ports 10h–FFh | [I/O checks and effects](monitor.md#command-refusals-and-port-effects) |
| 2Bh IO_OUT | port:u8, value:u8 | Write one byte to an admitted port | [I/O checks and effects](monitor.md#command-refusals-and-port-effects) |
| 2Ch BANK_INFO | None | Fixed result H = 01h, L = 0; no physical-memory inventory | [Diagnostic limits](monitor.md#diagnostic-limits), [record meaning](#diagnostic-records) |
| 2Dh SYSTEM_INFO | Writable 13-byte record | size:u8, abi:u8, app_mode:u8, os_mode:u8, common_base:u16, kernel_bank:u8, romfs_first_page:u8, irq_unexpected:u16, irq_unclaimed:u16, irq_last_source:u8 | [Monitor information](monitor.md#command-reference), [record meaning](#diagnostic-records) |

A nonzero `bank` byte returns `EINVAL`. The header constants `KOS_DIAG_MEM_BANK_MAX` (6) and `KOS_DIAG_BANK_MASK` (`7Fh`) do not describe the implemented range; use zero and the fixed `BANK_INFO` result above. These names and constants do not imply physical banks in the Mk2 memory model.

SYSTEM_INFO returns size 13 and version 1. Its `app_mode`, `os_mode`, `kernel_bank` and `romfs_first_page` bytes are zero placeholders; they do not report DAT context selection or ROM placement. `common_base` and the IRQ counters/source contain the corresponding system information.

### Returned records

Records are packed, in the field order shown, with little-endian multibyte values. The byte total is the output record size, not necessarily the value returned in HL; the selector table gives that result separately.

| Call | Returned record | Total |
|---|---|---:|
| GETINFO | `{size:u8, abi:u8, pid:u8, bank:u8, flags:u16}` | 6 bytes |
| RT_INFO | `{region_base:u16, region_size:u16, held:u8, reserved:u8[3]}` | 8 bytes |
| XMEM_INFO | `{requested:u16, allocated:u16, flags:u16, type:u8, reserved:u8}` | 8 bytes |
| SEG_INFO | `{size:u16, kind:u8, state:u8, handle:u16, zone:u8, view:u8, base:u16, flags:u16}` | 12 bytes |
| SYSTEM_INFO | `{size:u8, abi:u8, app_mode:u8, os_mode:u8, common_base:u16, kernel_bank:u8, romfs_first_page:u8, irq_unexpected:u16, irq_unclaimed:u16, irq_last_source:u8}` | 13 bytes |

GETINFO's field named `bank` holds the physical low-page identity; flag bit zero identifies the kernel launcher as parent. RT_INFO's `held` is 0 when free, 1 for the caller and 2 for another owner; its reserved bytes are zero.

XMEM_INFO reports sizes in pages for UNITS allocations. In SEG_INFO, an unbound DATA blob has zero zone and base, while a CODE row identifies the loader-prepared view. SYSTEM_INFO's zero placeholders and useful fields are described under [diagnostic records](#diagnostic-records).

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

A complete ordinary syscall block lies in `0100h–1FFFh`; normal caller buffers lie in `0100h–DFFFh` without wrap. Specific zero-length paths can bypass buffer validation; a generic zero-length predicate still requires a valid start. Strings use counted non-NUL path bytes (1–127), with a terminator appended only after a successful copy.

Startup at `0080h` is [process ABI data](../abi/kos/process.h). Program low stubs occupy `0000h–00FFh`; executable load base is `0100h`. Multibyte native records are little-endian and follow the target's packed SDCC layout assertions; host consumers decode wire bytes rather than assuming host structure padding.

### Entry into a native process

HL points at 0080h. Byte 0 is version 1, byte 1 is the raw tail length (0–125), and byte 2 begins the tail followed by NUL. An empty tail still gets a valid block. The loader supplies a return trap on the permanent stack. Returning directly to that trap reports EFAULT. Use EXIT to return an application status. Copy low startup bytes into ordinary caller storage before naming them as a syscall buffer.

### Native startup is a separate ABI boundary

The loader supplies a new program with a permanent stack, an entry point and a startup block containing its raw argument tail. It does not call the program's C main as if it were a linked nucleus function. The SDK startup code interprets that block and establishes the C application environment before transferring control to the application's entry routine.

An ordinary return instruction is not the native process-exit protocol. Returning into the loader's trap is a fault; the EXIT operation provides the status that the retained parent continuation expects. This is what allows the shell to resume the EXEC operation that created the child without requiring the shell and child to share a C stack.

## Entry, dispatch and return

After the CPU pushes the RST return PC, the gate captures SP without further pushes, moves to its common gate stack, saves preserved registers, captures the exact caller map and selects system context. The dispatcher runs with the caller's saved interrupt state. Return masks IRQs before using saved crossing state, restores registers/map before caller SP, offers event delivery and rebuilds the result. The ordinary enabled path ends with EI/RET.

RST 28h accepts the DATA open/close/replace and CODE enter/leave operations documented in [XMEM](../abi/kos/xmem.h). It preserves permanent execution/stack and changes only the selected zone through the fixed map body. It does not allocate a prepared descriptor.

A child launch is synchronous; exit returns status through the retained parent continuation. Valid EVENT_RETURN unwinds/redelivers through its retained event frame; an invalid invocation returns `EINVAL`. Personality takeover is explicitly nonreturning.

### Worked crossing: reading into a DATA view from a CODE segment

Consider a native program whose CODE zone currently exposes a loaded decoder and whose DATA zone exposes part of an image object. The decoder issues a file read into a DATA-zone pointer. Its permanent SDK wrapper builds the CALL block in the low argument area. At entry the logical addresses of both the decoder and the image depend on active views.

```mermaid
flowchart TB
    Entry["1. RST 30h in the process map<br/>CODE and DATA views active<br/>CPU pushes PC on the permanent process stack"]
    Entry --> Gate["2. Common entry<br/>Save SP and capture the exact working map<br/>Use the common gate stack"]
    Gate --> System["3. Select system context<br/>Fixed nucleus and lent process low page visible<br/>Caller map retained for return"]
    System --> Dispatch["4. Dispatch FILE operation<br/>Resolve destination through saved DATA entries<br/>Driver or ROMFS copies the bytes"]
    Dispatch --> Restore["5. Common return code<br/>Restore the captured CODE and DATA entries"]
    Restore --> Resume["6. Resume the process<br/>Restore original SP and PC"]
```

At step 2 it is not sufficient to identify the process by its page zero. That identifies the working context, not the whole map. At step 4 the destination pointer must be interpreted using the saved DATA-zone entries, even though the physical pages visible at that logical address in the system context are now different. The descriptor copy mechanism supplies that interpretation.

At step 5, restoring the home image rather than the captured image could put the return PC into a different CODE segment or hide the data just read. Likewise restoring SP before restoring its backing would risk reading the wrong return address. The ordering ensures the original execution resumes with the bytes and instructions it expected.

If an eligible deferred event is delivered during return, it uses the retained foreground context and permanent event path. Event-scoped mapping restrictions prevent the handler from dismantling the interrupted CODE activation or its previously opened DATA views. When the event returns, the original computation can continue.

## Interrupt state and permanent storage

Argument blocks, marshaling scratch, event trampolines and stack must remain permanently mapped. Shared SDK requests are serialized; event entry saves the designated low-data region rather than making every library reentrant. Callback code must obey its own residency rules.

The [sampling sequence in `kos_syscall_entry`](../kernel/syscall/entry.asm) handles the `LD A,I` behaviour described in its adjacent comment: an IRQ accepted immediately after the instruction can leave its P/V result clear even though interrupts were enabled. After the handler's EI/RETI, a repeated read can observe the enabled state. The gate samples up to three times, stopping at the first P/V-set result; if neither of the first two is set, it uses the third. It then executes DI and saves the sampled state. This is a retry sequence, not a majority vote.

NMI remains possible during DI regions and must not remap. Do not derive a whole-call stack bound from the gate reservation.

### Preserving the interrupt state is part of the ABI

A caller may enter with maskable interrupts enabled or disabled. The gate needs to perform sensitive state transitions without allowing an ordinary IRQ to observe an unusable stack or incomplete context. The dispatcher must nevertheless operate under the saved caller state, rather than silently enabling interrupts for callers that entered with them disabled or extending a short critical section through all provider work.

The return contract includes the saved IFF state as well as SP, preserved registers and mapping. The exact sampling and final instruction sequence matter because a Z80 can take an interrupt at a boundary between instructions. NMI is a separate case: it cannot be suppressed by the gate's DI sequence. The common-resident RT path must therefore obey the constraints on mapping and stack use explained in the [memory chapter](memory.md#reachability-during-interruptions).

An SDK event callback is not an independent thread with its own full copy of the process's scratch state. Its designated marshaling backup allows the native boundary to preserve certain interrupted requests, but does not make unrelated library singletons, file cursors or device streams generally reentrant.

## Error channels

Native errno, signed provider status and internal `EXE_EXEC_ERR_*` loader codes are distinct namespaces. SDK wrappers can collapse or narrow values as their source contracts state. A negative result can follow partial buffer or device effects; cleanup failures are often discarded.

Diagnostic public constants and monitor guards do not all describe the implementation's narrower accepted ranges. [Monitor](monitor.md#command-refusals-and-port-effects) documents this discrepancy. Raw native code is privileged enough to issue I/O; these checks are not memory protection against hostile programs.

### Native errno values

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
| `18h` | `KOS_EBOARD` | `EXEC` of a program built for another CPU board |

### Handling a refusal

For EXEC, an invalid argument block, inadmissible tail or malformed image returns carry set with A = EINVAL. A mismatched board returns EBOARD through the same channel. Missing source, exhausted resources and an execution-depth refusal use ENOENT, ENOSPC and EBUSY. Once the child runs and exits, EXEC returns carry clear and its 16-bit exit status in HL. A value such as `FF80h` is a child-supplied status, not a native refusal or a negative CALL result; check carry before interpreting it. A failed EXIT block instead synthesizes EFAULT for the terminating process.

For CALL, validate the wrapper before interpreting the frame. An invalid handle or malformed wrapper can fail before dispatch. A descriptor that the endpoint cannot use, an attempted reentrant call or a provider I/O error can surface as signed status. The frame prefix, in bytes, is op at 0, flags at 1, desc at 2, arg0 at 3 and little-endian arg1 at 4. The payload occupies bytes 6–29. Check the result channel before consuming payload or assuming the provider filled an OUT buffer.

## Frame and nesting bounds

Low data and descriptor capacity constrain calls independently of total process memory. IPC captures at most 4096 bytes per descriptor and has a four-deep nested-call bound. Use the public source contract for each operation's smaller limit. No copied timing table is an ABI guarantee.

## Implementation locator

| Source | Boundary |
|---|---|
| [Gate](../kernel/syscall/entry.asm) | Register, SP, map and IFF restoration |
| [Dispatcher/range checks](../kernel/syscall.c) | Selector and argument validation |
| [Object calls](../kernel/syscall/object.c), [SDK calls](../user/sdk/src/ipc.c) | Structural versus signed result channels |
| [IPC](../kernel/ipc/ipc.c) | Frame status and descriptor lifetime |
| [View entry](../kernel/memory/mk2/view_ops.asm) | RST 28h transitions |
| [Event trampoline](../user/sdk/src/event_entry.asm) | Handler marshaling backup and return |

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [SDK](sdk.md) · [EXE](exe-format.md) · [Devices](devices.md) · [Namespace](vfs.md)
