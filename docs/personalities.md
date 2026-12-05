# One-way personality takeover

## Taking over the machine

A personality takeover hands all eight logical pages to an image assembled by the current program. It is an irreversible native syscall, with no returning process bridge or managed CP/M personality implementation. [The XMEM ABI](../abi/kos/xmem.h) and [SDK process contract](../user/sdk/include/kos/process.h) own its public records and calls.

## Native and alternative execution

Ordinary [process execution](architecture.md#5-from-shell-to-child-and-back) preserves a parent continuation. A personality caller instead builds its machine image in owned object pages and accepts abandonment of OS process, object, driver and console state.

## Preparing the target image

The caller owns the eight page records and target image. The cold syscall body validates and resolves physical pages while the OS is intact. The fixed mapper switch remains executable while selecting the takeover map and entering the supplied address. RT/IOC/sound/CTC paths provide limited shutdown attempts.

## Admission record

The request contains exactly eight object-page records, reserved fields zero and a target entry address. Each object handle/page must resolve to caller-owned SRAM. The SDK wrapper stages the request; it does not implement a loader, filesystem bridge or emulator for the destination machine.

## Eight-page map and entry constraints

The resolved eight-byte physical page list covers the entire 64 KiB logical space. The request/list are copied into stable stack storage before teardown. The entry-minus-two and entry-minus-one bytes must not overlap the executing fixed-switch byte range, because transition pushes can touch them. This is not general validation of target opcodes or a complete target-stack safety proof.

## The irreversible handoff

Before DI, the kernel validates block/count/list/reserved fields and resolves every page. After admission it masks IRQs, redirects RT to idle, attempts IOC RT-object release and sound reset, stops all four physical CTC channels, and calls the fixed mapping switch. Accepted takeover does not return. The target owns its CPU/memory/peripheral setup.

## Interrupt and hardware obligations

No caller pointer needed after remapping may name hidden storage. The shutdown helper copies endpoint names to an eight-byte stack buffer before a namespace cold-set lookup. NMI is not masked by DI; route/clock ordering must respect the source contracts. A valid entry address alone does not prove the destination's interrupt vectors or stack are usable.

## Admission and failed shutdown

Invalid admission returns `EINVAL` before irreversible teardown. Missing optional endpoints are skipped and teardown IPC statuses ignored. There is no rollback after acceptance and no promise that every device acknowledges shutdown. Pages and OS records are abandoned rather than normally freed.

## Memory and timing requirements

Takeover requires eight resolved pages and valid transition storage. No return-latency, stack maximum or physical quiescence bound is established. Applications needing a managed return use ordinary `exec`, not takeover.

## Implementation locator

[Syscall implementation](../kernel/syscall/personality.c) owns admission/shutdown ordering. [DAT switch](../kernel/memory/mk2/dat_map.asm) owns the irreversible mapping/entry. [SDK wrapper](../user/sdk/src/personality.c), [RT route](../kernel/syscall/rt.c) and [CTC operations](../kernel/irq/ctc.c) define their respective contracts.

## Proposed returning CP/M environment

A CP/M transient program expects a guest page zero, BDOS entry points, a command tail and guest file control blocks. A returning design would need a resident guest runtime to translate console and file operations into native services. It would also need storage for the suspended native map and stack, a bridge reachable with the guest map installed, interrupt routing that works in both environments, and an exit path that restores the native parent and releases guest resources.

These are requirements for a proposed compatibility environment. The implemented takeover consumes an eight-page image and abandons the native continuation. Supplying a CP/M-shaped page zero to that syscall does not create BDOS services or a return bridge.

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [ABI](abi.md) · [Executable format](exe-format.md)
