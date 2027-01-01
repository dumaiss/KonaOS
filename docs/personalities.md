# One-way personality takeover

## Taking over the machine

A personality takeover hands all eight logical pages to an image assembled by the current program. It is an irreversible syscall, with no returning process bridge or managed CP/M personality implementation. [The XMEM ABI](../abi/kos/xmem.h) and [SDK process contract](../user/sdk/include/kos/process.h) own its public records and calls.

## KonaOS and alternative execution

Ordinary [process execution](architecture.md#5-from-shell-to-child-and-back) preserves a parent continuation. A personality caller instead builds its machine image in owned object pages and accepts abandonment of OS process, object, driver and console state.

### A compatibility environment is more than a memory image

A Z80 binary can assume a particular arrangement of memory, interrupt vectors, I/O ports and service entry points. The fact that its instructions are valid on this CPU does not establish that those assumptions are satisfied. A personality supplies an environment in which the binary's assumptions have meaning.

The implemented takeover provides the low-level change of address space needed to establish such an environment. It does not interpret guest instructions or provide the operating-system services expected by a guest program. A native launcher must prepare the target image, including the guest code and data, before invoking the syscall. Once the switch succeeds, the target is responsible for whatever services it requires.

```text
 native EXEC:      parent ──► native child ──► parent resumes

 takeover:         native launcher ──► eight-page destination
                                       (no native return)
```

The difference matters to application designers. An ordinary EXE can be used as a utility because the shell retains a continuation and the nucleus still owns the process and its resources. The takeover changes the environment in which the whole machine executes. The existing native mappings and ownership records are no longer a usable return contract. A launcher should finish any necessary native preparation before crossing that boundary.

## Preparing the target image

The caller owns the eight page records and target image. The prepared service CODE group validates and resolves physical pages before the takeover. The fixed mapper switch remains executable while selecting the takeover map and entering the supplied address. RT/IOC/sound/CTC paths provide limited shutdown attempts.

## Admission record

The request contains exactly eight object-page records with reserved fields zero, an operation and a target entry address. Each object handle/page must resolve to caller-owned SRAM. The SDK wrapper stages the request; it does not implement a loader, filesystem bridge or emulator for the destination machine.

## Pages outside the map

A target can be larger than 64 KiB. Its code then has to map further pages itself, and needs their physical numbers. The operation `RESOLVE` (SDK: `personality_pages()`) stores the numbers of eight records in a buffer and changes nothing else. A launcher calls it for as many lists as it needs and leaves the result in the target image. The call returns the first page of the running KonaOS image, which is 0 when no boot loader started it. [`kflash` and `kboot`](../user/update/update.c) are examples.

## Eight-page map and entry constraints

The resolved eight-byte physical page list covers the entire 64 KiB logical space. The request/list are copied into stable stack storage before teardown. The entry-minus-two and entry-minus-one bytes must not overlap the executing fixed-switch byte range, because transition pushes can touch them. This is not general validation of target opcodes or a complete target-stack safety proof.

## The irreversible handoff

Before DI, the kernel validates block/count/list/reserved fields and resolves every page. After admission it masks IRQs, redirects RT to idle, attempts IOC RT-object release and sound reset, stops all four physical CTC channels, and calls the fixed mapping switch. Accepted takeover does not return. The target owns its CPU/memory/peripheral setup.

## Interrupt and hardware obligations

No caller pointer needed after remapping may name hidden storage. The shutdown helper copies endpoint names to an eight-byte stack buffer before a lookup through the prepared namespace CODE view. NMI is not masked by DI; route/clock ordering must respect the source contracts. A valid entry address alone does not prove the destination's interrupt vectors or stack are usable.

## Admission and failed shutdown

Invalid admission returns `EINVAL` before irreversible teardown. Missing optional endpoints are skipped and teardown IPC statuses ignored. There is no rollback after acceptance and no promise that every device acknowledges shutdown. Pages and OS records are abandoned rather than normally freed.

## Memory and timing requirements

Takeover requires eight resolved pages and valid transition storage. No return-latency, stack maximum or physical quiescence bound is established. Applications needing a managed return use ordinary `exec`, not takeover.

## Implementation locator

[Syscall implementation](../kernel/syscall/personality.c) owns admission/shutdown ordering. [DAT switch](../kernel/memory/dat_map.asm) owns the irreversible mapping/entry. [SDK wrapper](../user/sdk/src/personality.c), [RT route](../kernel/syscall/rt.c) and [CTC operations](../kernel/irq/ctc.c) define their respective contracts.

## Running CP/M programs

**Nothing here is built.** There are two ways, for two purposes:

| | A runner for `.COM` files | A CP/M system as an image |
|---|---|---|
| What runs | one program, as an ordinary KonaOS process | ZSDOS or another CP/M, alone on the machine |
| Afterwards | back in the shell or on the desktop | reset |
| Files | those of the card | its own disks |
| Needs | a new program, probably no change in the kernel | a port of the CP/M system |

### A runner, `cpm FILE.COM`

It takes the place of BDOS and the console part of the BIOS, and passes the work on to KonaOS. No CP/M system is needed, no takeover and no bridge back: it is a normal program that ends normally.

A `.COM` file suits a KonaOS process, because both load at `0100h`. The first page is shared like this:

| Address | CP/M | KonaOS |
|---|---|---|
| `0000h`, `0005h` | warm boot, BDOS | free |
| `0020h–003Ah` | restarts, rarely used | `RST 20h`, `28h`, `30h`, `38h` |
| `0040h–005Bh` | mostly unused | [private spans of a launch](abi.md) |
| `005Ch–007Fh` | default file control blocks | **NMI entry at `0066h`** |
| `0080h–00FFh` | arguments, then the default record buffer | startup block, console handles at `00FEh` |

What follows from it:

- **The NMI entry is overwritten** as soon as the program uses its control block, and a real-time interrupt would then run into a file name. The runner must own the real-time clock with `RT_REGISTER` while the program runs, and leave the clock stopped. If another program owns it, the runner refuses to start.
- **Copy the arguments and handles out of `0080h–00FFh`** before the program starts.
- **System calls take no buffer below `0100h`.** Records for the default buffer at `0080h` go through a buffer of the runner.
- The runner lies at the top of the program's memory, below `E000h`, and the word at `0006h` points to its start. Programs take this as the end of their memory. About 48 KB should remain, an estimate.

The work is in the files: control blocks and records of 128 bytes become file operations, with random access and searches such as `*.*`. The console needs a translation if a program expects another terminal.

Programs that use hardware directly, read sectors of a disk, or rely on extras of ZSDOS such as file dates will not run.

### A CP/M system as an image

[`kboot`](loader.md#from-konaos) starts any image that keeps the [rules for the start](boot.md#where-the-image-starts), and a reset returns to KonaOS. The system must:

- have the header with the signature `KonaOS`, page count and checksums
- run in mapped mode and count its pages from register I
- set up interrupts and all devices itself. IOC, video, sound and serial chip have not been reset
- not use the pages from `C3h` on as free memory while its image is still needed there
- not write sectors to a card with files of KonaOS. A disk image in a file avoids this

It can also be flashed in place of KonaOS. `kflash` is then missing, so the way back is the [monitor](loader.md#the-monitor) on the serial port.

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [ABI](abi.md) · [Executable format](exe-format.md)
