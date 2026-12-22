# Monitor and diagnostic boundary

## Starting the monitor

The monitor is an ordinary recovery/inspection program with a `Z80>` prompt. Local production boots KView. A failed desktop launch falls back to the root shell. If that shell fails to load or initialize, the launcher selects `/system/monitor.exe`. Quit with `q` to retry the shell. A failed recovery monitor load or nonzero recovery monitor exit halts the machine. See [boot policy](boot.md#reset-to-launcher).

## Console and serial input

Commands use SDK console, synchronous execution and diagnostic syscalls. The monitor also polls an optional `/dev/serial/0` lane and routes echo back to the byte source. Kernel diagnostic admission determines accessible memory/ports; the monitor validates command syntax before calling the kernel.

## Command processing

[Monitor main](../user/monitor/monitor.c) owns line editing, input multiplexing and dispatch. Separate memory/I/O/exec members parse commands and call the SDK. Shared hexfmt/hexdump/status helpers format results. [Kernel diagnostics](../kernel/syscall/diag.c) validates requests and resolves caller pages.

## Command reference

| Command | Operation |
|---|---|
| H or ? | Help |
| R | Process/system/IRQ information |
| D address length | Dump current caller map in 16-byte rows |
| M address value | Write one admitted byte |
| I port / O port value | Diagnostic input/output |
| X path [tail] | Synchronous program execution |
| B | Request IOC reboot |
| Q | Exit |

Numeric command arguments are hexadecimal and validated for trailing text/ranges. Command letters accept lowercase. [Diagnostic SDK/ABI contracts](../user/sdk/include/kos/diag.h) own exact structures and current implementation caveats.

## Inspection ranges

Memory diagnostics use the caller's current map. The banner prints a one-byte program BSS scratch address for inspecting/modifying without choosing a kernel internal location.

Memory reads allow `0000h–DFFFh`; writes protect low stubs and use the published write bounds. Common memory is outside these commands. The line editor has bounded local storage; raw tail length follows process startup constraints.

## An interactive session

Startup prints process information and binds the optional lane if present. The loop edits one command line, parses/dispatches and returns to the prompt. Console polling takes priority; a shared serial stream is consumed once through whichever path wins.

X splits path from raw tail, invokes `run`, prints a child status on normal return and reprompts. `/system` and `/fs` paths can route through VFS despite the help string's narrower wording. The child gets fresh standard console bindings, not the monitor's handle instances. Q exits through normal SDK teardown; B requests controller reset.

### A first inspection at the prompt

Enter `?` for the command list, then `R` for process and interrupt information. The banner prints an address in the monitor's own writable BSS. Use the dump command on that address, change one byte there with `M`, then dump it again. This exercises parsing, the diagnostic argument block and the caller's current map without borrowing another program's storage. To interpret a system snapshot, keep the unexpected and unclaimed IRQ counters alongside the last source byte.

## Safe inspection

The monitor is a live program: admitted writes and I/O can alter device/program state. Kernel range checks are not a whole-machine debugger or hostile-code sandbox. Exact caller map and mapping-safe copy primitives determine what address bytes mean.

## Command refusals and port effects

Malformed input prints argument/command errors; syscall refusal prints the returned code. Port admission requires an 8-bit port at least `10h`, then the hardware helper performs raw IN/OUT with B=0. There is no additional device-validity or acknowledgment check; accepted port numbers do not prove an attached device responds.

Memory/I/O reads and writes are not transactional. Reboot can return refusal (`ENODEV`, RT conflict or `EIO` after a returning attempt). It does not implement a local warm-ROM jump. A failed optional serial bind leaves console-only operation.

## Diagnostic limits

Dump requests are bounded below `E000h` and read in small formatted rows. Diagnostic calls/console output can dominate latency; no benchmark/IRQ timing conclusion follows from interactive output. Physical peripheral effects require board-specific validation.

## Implementation locator

[Dispatch/input](../user/monitor/monitor.c) · [Memory](../user/monitor/monitor_mem.c) · [I/O](../user/monitor/monitor_io.c) · [Execution](../user/monitor/monitor_exec.c) · [Kernel diagnostics](../kernel/syscall/diag.c) · [Port helper](../kernel/syscall/diag_io.asm) · [Boot selection](../systems/production.json)

## Further reading

[Boot](boot.md) · [ABI](abi.md) · [Memory](memory.md) · [SDK](sdk.md) · [Namespace](vfs.md)
