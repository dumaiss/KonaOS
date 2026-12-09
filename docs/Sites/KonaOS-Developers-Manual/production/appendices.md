# B | Status and error codes

First identify the boundary that produced the value. A carried syscall refusal places the positive errno in A. Public wrappers commonly return its negative as a C integer. A successful CALL gate can return a negative provider status. A successful EXEC gate can return any 16-bit child exit status. Buffered routines also have their own EOF, short-count and error-indicator conventions. Read the individual contract before translating a value into a diagnostic.

@errors

Report the operation, path or handle and requested size with the status. EBUSY can identify a live owner. ENOSPC can identify a closed view whose descriptor still consumes a slot. For ENODEV on a card path, check media presence. A retry should address the reported condition.

# C | Executable geometry

Every multi-byte integer here is little-endian. Offsets in the header and segment rows are byte offsets from the start of the file. A link base is a CPU address. A zone describes logical pages. A page count is rounded independently per segment. These distinctions matter when inspecting a packer refusal on the host.

### Header directory

| Byte offset | Field or field group | Interpretation |
| --- | --- | --- |
| 00h | magic, 4 bytes | ASCII KEX2 |
| 04h–07h | format, ABI, flags, board | One byte each. This edition uses 4, 3, 0, 1 |
| 08h, 0Ah, 0Bh | header size, row count, page total | 16-bit size 40, followed by two 8-bit counts |
| 0Ch, 0Eh | primary image and BSS sizes | 16-bit counts. Only the first consumes file payload |
| 10h, 12h | entry offset and stack size | 16-bit values. Add 0100h to obtain the entry address |
| 14h, 18h, 1Ch | segment table offset, primary payload offset, file size | Three 32-bit values. File size must be exact |
| 20h–23h | four zone declarations | One byte each. Zero marks an unused slot |
| 24h, 26h | stack top and reserved | 16-bit top is exclusive. Reserved word is zero |

### Segment directory

Each 16-byte row begins with its 8-bit ID at 00h and kind at 01h (2 DATA, 3 CODE). Image and BSS lengths occupy words at 02h and 04h. The zone byte is at 06h and zero flags at 07h. Absolute payload offset is a 32-bit value at 08h. Link base is a word at 0Ch. The word at 0Eh is reserved and zero. IDs ascend from one. Bound segments fit their declared zone and use its base. An unbound DATA blob has zero base and zone. Summed image and BSS length must fit 65,535 bytes in each row. A bound row can meet this limit and still overflow its narrower zone.

Decode each nonzero zone byte by extracting first page from bits 0–2, page count from bits 3–5 and use from bits 6–7 (1 DATA, 2 CODE). For example, 52h gives first page 2, count 2 and use 1. Its logical span is 4000h–7FFFh. A CODE declaration of 94h gives pages 4–5 at 8000h–BFFFh. These runs can coexist. A stack ending at E000h with size 0200h occupies DE00h–DFFFh and touches neither. A zone extended into page 6 would cover this stack and fail admission.

### An actual primary image

The chapter 2 ARGVIEW build with the edition kit and SDCC 4.5.0 produced a 4,838-byte file. Its 40-byte header precedes 4,798 primary bytes. The manifest records 295 additional BSS bytes, a 256-byte stack, a stack top of E000h and entry offset 005Dh. The loader enters at 015Dh. Adding the BSS size to the expected file length would incorrectly reject this file. In this build there are no segment payloads to add. Compiler or kit changes can move these figures.

For another EXE first check identity and exact byte length. Check that each nonempty file extent lies inside it and is disjoint from the header, table and other payloads. Next check the in-memory extent including BSS, the entry and the exclusive stack interval. Finally round each segment independently to 8 KiB pages and add the page counts. For example, two one-byte segments consume two pages of segment backing, regardless of their proximity in the file. Admission still depends on resources available when the child is launched.

# D | The assembly boundary

Use the packed definitions under `include/abi/kos` for binary offsets. An assembly caller of RST 30h places the selector in A and a pointer to the complete low argument record in HL where needed. The nucleus admits ordinary records wholly in 0100h–1FFFh and ordinary buffers wholly in 0100h–DFFFh. It restores the working map, SP, BC, DE, IX, IY and saved interrupt-enable state on ordinary return. AF and HL carry results. Alternate registers have no general preservation guarantee here. Test carry before interpreting HL on a two-channel operation.

### Calling GETINFO by hand

This Z80 fragment uses a six-byte low record supplied by the program. Link `info_record` entirely in 0100h–1FFFh. Reserving six bytes of BSS somewhere in the image is insufficient if the linker placed it above the syscall record window.

~~~asm
    ld   hl,#info_record
    ld   a,#0x04
    rst  0x30
    jr   c,info_refused
    ; HL = 6. Byte 2 of info_record now holds the PID.
~~~

On the carried path A contains the errno. Save it before using A to format a diagnostic. GETINFO writes directly to the supplied block. XMEM_INFO and SEG_INFO, by contrast, take an input block that names a separate destination record. A correct result size does not tell you which pointer should receive it.

### RST 30h selector map

| Selectors, hex | Operations in ascending order | Record or result to check |
| --- | --- | --- |
| 00 | EXIT | 16-bit status. Accepted call does not return |
| 04–06 | GETINFO, EXEC, BIND | Six-byte process info, 16-bit child status, or new handle and type |
| 07–0B | CALL, UNBIND, NS_ENUM, CHDIR, GETCWD | CALL has a 32-byte inline frame and separate descriptor. Enumeration updates a cookie |
| 0C–0F | REBOOT, NOTIFY, EVENT_RETURN, PERSONALITY | A live event return resumes the retained frame. Admitted personality takeover leaves KonaOS |
| 10–12 | RT_REGISTER, RT_RELEASE, RT_INFO | Route registration is independent of clock ownership. RT_INFO writes eight bytes |
| 20–24 | XMEM_ALLOC, XMEM_FREE, XMEM_READ, XMEM_WRITE, XMEM_INFO | For UNITS allocations, interpret info sizes in pages |
| 26 | SEG_INFO | Twelve-byte descriptor including handle, zone, prepared view and logical base |
| 28–2B | MEM_READ, MEM_WRITE, IO_IN, IO_OUT | Operate in the caller’s map or at an admitted I/O port |
| 2D | SYSTEM_INFO | Nine-byte IRQ snapshot, record version 2 |
| 2E–2F | VIEW_PREPARE, VIEW_RELEASE | Prepare returns an identity and writes address/span. Release a closed descriptor |

Unassigned selectors, including 25h, 27h and 2Ch, return ENOSYS. In particular, the selector 28h at RST 30h is a diagnostic memory read. The instruction RST 28h invokes an entirely different gate.

### RST 28h mapping transitions

| H | Other input | Success in HL |
| --- | --- | --- |
| 1, OPEN | L = prepared DATA view | Zero, now visible |
| 2, CLOSE | L = top DATA view | Zero, predecessor restored |
| 3, ENTER | L = pinned CODE descriptor | New activation cookie |
| 4, LEAVE | L = top activation cookie | Zero, predecessor restored |
| 5, REPLACE | L = incoming DATA view, E = outgoing top | Zero, incoming view visible |

Carry and A indicate a refusal. IX, IY, alternate registers and interrupt state are preserved by this gate. AF, BC, DE and HL are scratch or result registers. Repeated CODE entry on the same descriptor still allocates an activation. Closing below the top gives EBUSY. A handler may open its own DATA views, but cannot close views from before delivery or enter/leave CODE. An unsuccessful transition keeps the previous visible mapping.

### Crossing into a different environment

A personality is a whole-machine takeover for a launcher with a page image. The admission record supplies eight object/page entries and an entry address. Ensure every required byte of the destination environment, including its own interrupt and stack handling, is ready before requesting transfer. On successful takeover there is no ordinary function return or suspended application to resume. A tool that simply needs more memory should normally use an EXE with extended storage and named zones. Those retain the services and orderly return described in this manual.

# E | Subject index

The links identify the discussion in the manual. For individual call descriptions and declarations, consult the separate [KonaOS SDK Reference](../KonaOS-SDK-Reference/index.html).

| Subject | Where to read |
| --- | --- |
| ABI, argument records, carry, RST | [The assembly boundary](#app-d), [service calls](#ch6) |
| Application installation, shell, debugger | [Running an executable](#ch17), [first build](#ch2) |
| Audio deadlines, timer, real time | [Sound](#ch15), [events](#ch10), [throughput](#ch11) |
| BSS, stack, callbacks, placement | [Build rules](#ch5), [the working map](#ch4), [geometry](#app-c) |
| Buffered files, short writes, flush | [File and stream semantics](#ch7), [failure recovery](#ch18) |
| Catalog, compaction, cursor, CRC | [Resource containers](#ch14) |
| Child process, CWD, exit status | [Process entry and exit](#ch3), [path binding](#ch6) |
| Clipping, dirty cells, forms, keys | [Text surfaces](#ch12), [input devices](#ch9) |
| CODE, DATA, far calls, descriptors | [Segmented storage](#ch8), [design examples](#ch16) |
| Controllers, mouse, serial | [Peripheral ownership](#ch9) |
| CSM, PCM, PSG, ZTR, ZVG | [Sound and sampled audio](#ch15) |
| Errors, errno, resource ceilings | [Status codes](#app-b), [limits and recovery](#ch18) |
| File offsets, readers, refill budgets | [Streams and I/O budgets](#ch11), [containers](#ch14) |
| Graphics, KIMG, palette, upload, VRAM | [Bitmap graphics](#ch13) |
| IPC cost, cache hits, file and object transfers | [Crossing and transfer costs](#app-a) |
| KEX2, EXE fields, page arithmetic | [Executable geometry](#app-c) |
| Mapping, object lifetime, XMEM | [The working map](#ch4), [views and overlays](#ch8) |
| Monitor, reboot, recovery, ROM | [Installing and examining an executable](#ch17) |
| Timing, measurement, underruns | [Events and clocks](#ch10), [stream budgets](#ch11), [sound](#ch15) |

### Technical shelf

When diagnosing a discrepancy, use the records that belong to the exact kit and system image under test. The following names refer to files in the KonaOS source checkout or installed kit.

| Question | Primary material |
| --- | --- |
| What can this C caller pass and retain? | The declaration and contract in the installed `include` tree. The standalone SDK Reference includes the public and ABI headers in its offline reader |
| Why did the layout move or the packer refuse? | `mk/kos.mk`, the program’s `place/placement.txt`, its linked map and manifest. Consult `docs/sdk.md`, `docs/memory.md` and `docs/exe-format.md` for the rules |
| What bytes cross the gate? | `include/abi/kos` and `docs/abi.md`. Distinguish the selector argument block from the provider’s frame |
| Which service owns a file or peripheral? | `docs/vfs.md`, `docs/filesystem.md` and `docs/devices.md`. The configured image determines which providers are present |
| Which rendering or playback operations have partial effects? | `docs/tui-sdk.md`, `docs/gfx-sdk.md` and `docs/snd-sdk.md` with the corresponding public headers |
| How can another tool make a compatible asset? | `docs/kres-format.md`, `docs/kres-sdk.md`, `docs/ZTR-Format.md`, `docs/csm-language.md` and the kit’s image and audio converters |
| How was the system started? | The selected system configuration, `docs/boot.md` and `docs/monitor.md`. Compare the runtime map with the matching image |
