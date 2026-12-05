# Native register ABI

## The assembly interface

This is the assembly-facing register/crossing reference for native programs. [Public ABI headers](../abi/kos/syscall.h) own selectors and packed records; SDK headers own C signatures. The C compiler's private calling convention is not the syscall ABI.

## System entry from a working map

RST 30h transfers from a working process map through common code to the system context. The gate lends the process's page zero at system entry 0 so low argument blocks stay visible. A nonzero working identity identifies page zero, not a bank-number/latch-mode encoding. [Memory](memory.md) owns DAT details.

## Gate and dispatcher

The common gate saves/restores crossing state. The fixed dispatcher validates selectors and enters cold implementations through fixed veneers. Namespace/IPC routing produces typed provider results. SDK wrappers marshal into serialized low data and translate carried errors into their documented C return values.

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

### RST 30h selector inventory

Fields are listed in increasing address order. The widths are in bits. A field of type u16 used as a pointer is a logical address in the caller's map. Set reserved fields to zero.

| number | name | block (in) | result |
|---|---|---|---|
| `00h` | `EXIT` | `{status:u16}` | does not return |
| `04h` | `GETINFO` | record at the block | `HL` = 6 |
| `05h` | `EXEC` | `{path:u16, length:u16, args:u16, args_length:u16}` | `HL` = the child's exit status |
| `06h` | `BIND` | `{path:u16, length:u16, flags:u16, type:u8 out, reserved:u8}` | `HL` = handle; `type` written |
| `07h` | `CALL` | `{handle:u8, op:u8, flags:u8, frame_length:u8, buffer:u16, length:u16, direction:u8, reserved:u8, frame:32 bytes, status:i16}` | `HL` = the protocol status |
| `08h` | `UNBIND` | `{handle:u8}` | `HL` = 0 |
| `09h` | `NS_ENUM` | `{path:u16, length:u16, cookie:u16 in/out, out:u16, out_size:u16, count:u16 out}` | `HL` = entries written |
| `0Ah` | `CHDIR` | `{path:u16, length:u16}` | `HL` = 0 |
| `0Bh` | `GETCWD` | `{buffer:u16, length:u16}` | `HL` = length without the NUL |
| `0Ch` | `REBOOT` | none | External reset does not return. Missing IOC gives ENODEV, an RT conflict gives EBUSY, and a returning reset attempt gives EIO. |
| `0Dh` | `NOTIFY` | `{handle:u8, reserved:u8, handler:u16, trampoline:u16}` | `HL` = 0 |
| `0Eh` | `EVENT_RETURN` | none | Resumes retained event frame. Invalid call returns `EINVAL` |
| `0Fh` | `PERSONALITY` | `{list:u16, count:u8, reserved:u8, entry:u16}` | Accepted takeover does not return. Each of the eight list records is `{handle:u16, page:u8, reserved:u8}`. |
| `10h` | `RT_REGISTER` | `{handler:u16}` | `HL` = 0; the handler must lie in the RT region (`KOS_EINVAL`), `KOS_EBUSY` while another program holds it |
| `11h` | `RT_RELEASE` | none | `HL` = 0 |
| `12h` | `RT_INFO` | `{buffer:u16}` | 8-byte record at `buffer`: region base, size, held (0 free, 1 the caller, 2 another program) |
| `20h` | `XMEM_ALLOC` | `{size:u16, flags:u16}` | `HL` = object handle |
| `21h` | `XMEM_FREE` | `{handle:u16}` | `HL` = 0 |
| `22h` | `XMEM_READ` | `{handle:u16, offset:u16, buffer:u16, length:u16, offset_high:u8, reserved:u8}` | HL = bytes moved |
| `23h` | `XMEM_WRITE` | as `XMEM_READ` | `HL` = bytes moved |
| `24h` | `XMEM_INFO` | `{handle:u16, buffer:u16}` | 8-byte record at `buffer` |
| `25h` | Reserved | — | `ENOSYS` |
| `26h` | `SEG_INFO` | `{segment:u8, reserved:u8, buffer:u16}` | 12-byte segment record at buffer |
| `27h` | Reserved | — | `ENOSYS` |
| `28h–2Dh` | Diagnostics | See diagnostic records below | Selector-specific |
| `2Eh` | `VIEW_PREPARE` | `{handle:u16, offset:u16, offset_high:u8, zone:u8, length:u16, address:u16 out, span:u16 out}` | `HL` = view id |
| `2Fh` | `VIEW_RELEASE` | `{view:u8, reserved:u8}` | `HL` = 0 |

### Diagnostic records

| Selector | Argument at HL | Result |
|---|---|---|
| 28h MEM_READ | bank:u8, reserved:u8, address:u16 | Byte in HL, addresses 0000h–DFFFh |
| 29h MEM_WRITE | bank:u8, value:u8, address:u16 | Write one byte, addresses 0100h–DFFFh |
| 2Ah IO_IN | port:u8 | Byte in HL, ports 10h–FFh |
| 2Bh IO_OUT | port:u8, value:u8 | Write one byte to an admitted port |
| 2Ch BANK_INFO | None | H = 01h, L = 0 |
| 2Dh SYSTEM_INFO | Writable 13-byte record | size:u8, abi:u8, app_mode:u8, os_mode:u8, common_base:u16, kernel_bank:u8, romfs_first_page:u8, irq_unexpected:u16, irq_unclaimed:u16, irq_last_source:u8 |

For diagnostic memory requests bank must be zero. It selects the caller's current map. SYSTEM_INFO returns version 1 and reports zero in the mode and bank compatibility fields and romfs_first_page.

### Returned records

GETINFO writes size:u8, abi:u8, pid:u8, low-page identity:u8 and flags:u16. Flag bit zero identifies the kernel launcher as parent. RT_INFO writes region base:u16, region size:u16, held:u8 and three reserved bytes. Held is 0 when free, 1 for the caller, 2 for another owner.

XMEM_INFO writes requested:u16, allocated:u16, flags:u16, type:u8 and reserved:u8. UNITS allocations report sizes in pages. SEG_INFO writes size:u16, kind:u8, state:u8, handle:u16, zone:u8, view:u8, base:u16 and flags:u16. An unbound DATA blob has zero zone and base. A CODE row identifies the loader-prepared view.

### RST 28h view and activation gate

| H | Input | Success in HL |
|---|---|---|
| 1 OPEN | L = prepared DATA view | 0 |
| 2 CLOSE | L = top DATA view | 0 |
| 3 ENTER | L = pinned CODE descriptor | New activation cookie |
| 4 LEAVE | L = top activation cookie | 0 |
| 5 REPLACE | L = incoming DATA view, E = outgoing top | 0 |

Success clears carry. Refusal sets carry and A gives errno. IX, IY, the alternate registers and interrupt state are preserved. AF, BC, DE and HL are scratch/result registers. Dead or foreign identities, invalid operations and attempts to close a closed DATA view return EINVAL. OPEN of an already open view or CLOSE of an open view below the top returns EBUSY. CODE activations nest even on the same descriptor. Exhausting the activation pool returns ENOSPC. Event handlers may open their own DATA views but cannot close pre-handler views or enter or leave CODE activations. An unsuccessful operation leaves the previously visible top intact.

## Address windows and startup data

A complete ordinary syscall block lies in `0100h–1FFFh`; normal caller buffers lie in `0100h–DFFFh` without wrap. Specific zero-length paths can bypass buffer validation; a generic zero-length predicate still requires a valid start. Strings use counted non-NUL path bytes (1–127), with a terminator appended only after a successful copy.

Startup at `0080h` is [process ABI data](../abi/kos/process.h). Program low stubs occupy `0000h–00FFh`; executable load base is `0100h`. Multibyte native records are little-endian and follow the target's packed SDCC layout assertions; host consumers decode wire bytes rather than assuming host structure padding.

### Entry into a native process

HL points at 0080h. Byte 0 is version 1, byte 1 is the raw tail length (0–125), and byte 2 begins the tail followed by NUL. An empty tail still gets a valid block. The loader supplies a return trap on the permanent stack. Returning directly to that trap reports EFAULT. Use EXIT to return an application status. Copy low startup bytes into ordinary caller storage before naming them as a syscall buffer.

## Entry, dispatch and return

After the CPU pushes the RST return PC, the gate captures SP without further pushes, moves to its common gate stack, saves preserved registers, captures the exact caller map and selects system context. The dispatcher runs with the caller's saved interrupt state. Return masks IRQs before using saved crossing state, restores registers/map before caller SP, offers event delivery and rebuilds the result. The ordinary enabled path ends with EI/RET.

RST 28h accepts the DATA open/close/replace and CODE enter/leave operations documented in [XMEM](../abi/kos/xmem.h). It preserves permanent execution/stack and changes only the selected zone through the fixed map body. It does not allocate a prepared descriptor.

A child launch is synchronous; exit returns status through the retained parent continuation. Valid EVENT_RETURN unwinds/redelivers through its retained event frame; an invalid invocation returns `EINVAL`. Personality takeover is explicitly nonreturning.

## Interrupt state and permanent storage

Argument blocks, marshaling scratch, event trampolines and stack must remain permanently mapped. Shared SDK requests are serialized; event entry saves the designated low-data region rather than making every library reentrant. Callback code must obey its own residency rules.

The gate's IFF sampling compensates for the documented LD A,I interrupt sampling race with up to three reads. NMI remains possible during DI regions and must not remap. Do not derive a whole-call stack bound from the gate reservation.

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

For EXEC, an invalid argument block, inadmissible tail or malformed image returns EINVAL. A mismatched board returns EBOARD. Missing source, exhausted resources and an execution-depth refusal are distinct outcomes (ENOENT, ENOSPC and EBUSY). A failed EXIT block instead synthesizes EFAULT for the terminating process.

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
