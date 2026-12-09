# A | Crossing and transfer costs

A 512-byte read has a price only after you say where the bytes are coming from and where they are going. On the measured path, moving the destination of an uncached read from page zero to high memory added 13,616 T-states. The request size, file interface and number of useful bytes stayed the same. That difference is large enough to matter when the next audio page is almost due.

### Reading the measurements

The figures come from **Crossing and transfer costs** in the KonaOS architecture documentation (`docs/architecture.md`). They were recorded with simulator peripheral peers at 10 MHz. Raw service probes span RST 30h through return with maskable interrupts disabled. The SDK probes include their wrapper through return. Device waits follow the simulated peer. Use these observations to compare paths, then measure the intended board, medium and interrupt load for a deadline.

One Z80 T-state lasts 0.1 µs at 10 MHz. Divide a T-state count by 10,000 to obtain milliseconds. TIMER counts in chapter 11 use a different unit, 25.6 µs per count. All times below are rounded to the displayed precision. Each total already includes the work performed inside its measured boundary.

@plate refill-cost

### Gate, file and object transfers

| Operation and destination | State or request | T-states | Time at 10 MHz |
| --- | --- | ---: | ---: |
| Unassigned syscall | Gate round trip | 1,921 | 0.1921 ms |
| Null IPC | Empty request | 7,359 | 0.7359 ms |
| FILE to page zero | 512 B, handle ring hit | 25,859 | 2.5859 ms |
| FILE to page zero | 512 B, block-cache hit | 26,865 | 2.6865 ms |
| FILE to page zero | 512 B, uncached stream | 72,791 | 7.2791 ms |
| FILE to high memory | 512 B, uncached stream | 86,407 | 8.6407 ms |
| FILE to high memory | 512 B, cache-populating miss | 98,911 | 9.8911 ms |
| XMEM to caller | 512 B, within one logical page | 14,620 | 1.4620 ms |
| Caller to XMEM | 512 B, within one logical page | 14,614 | 1.4614 ms |
| XMEM to caller | 512 B, crossing a logical page | 15,842 | 1.5842 ms |
| Caller to XMEM | 512 B, crossing a logical page | 15,836 | 1.5836 ms |
| SDK fread | 8 × 512 B, block-cache hit | 157,988 | 15.7988 ms |
| SDK fread | 8 × 512 B, cache-populating miss | 706,728 | 70.6728 ms |

A ring hit consumes bytes already retained for the reading handle. A provider block-cache hit skips controller I/O but still delivers bytes to the application. On an uncached stream the provider may lend a destination in page zero to the receive path. High memory requires intermediate receive and copy work. Populating the cache adds another distinct operation. Keep these cases separate in a performance report. Adding the null IPC time to the FILE total would charge part of the same crossing twice.

The two SDK reads delivered 4 KiB apiece. Dividing payload by measured duration gives approximately 253 KiB/s on the cache-hit path and 56.6 KiB/s on the populating miss. These are effective rates for the entire measured call. They cannot determine the card’s sustained bandwidth. If your refill must finish within 20 ms, the hit fits with about 4.2 ms to spare and the miss overruns by about 50.7 ms, before any decoding or drawing. Testing only repeated reads of the same block would hide the more expensive case.

### Mapping transitions and interrupt exposure

For the following probes a transition spans its calling RST or CALL through return. The masked column counts T-states of instructions that began with IFF1 clear. The table includes no application work performed while the view is open. The two cached veneer entries report overhead relative to a 27-T direct no-op call.

| Transition | Total T-states | Masked T-states | Total at 10 MHz |
| --- | ---: | ---: | ---: |
| DATA OPEN, two pages | 829 | 763 | 82.9 µs |
| DATA REPLACE, two pages | 1,053 | 987 | 105.3 µs |
| DATA CLOSE to preceding view, two pages | 1,000 | 934 | 100.0 µs |
| DATA CLOSE to home, two pages | 1,061 | 995 | 106.1 µs |
| CODE ENTER, first activation | 1,073 | 1,007 | 107.3 µs |
| CODE ENTER above another segment | 1,123 | 1,057 | 112.3 µs |
| CODE LEAVE to preceding activation | 1,142 | 1,076 | 114.2 µs |
| CODE LEAVE to home | 1,149 | 1,083 | 114.9 µs |
| Cached banked veneer, overhead | 2,532 | 2,090 | 253.2 µs |
| Cached ordinary veneer, overhead | 2,936 | 2,090 | 293.6 µs |

Suppose two prepared DATA pages can be opened once while a routine examines 512 adjacent bytes. Opening and closing to home costs 1,890 T, or 189 µs. Spread over the span, that is about 3.69 T per byte in transitions. Opening and closing around each individual byte would cost 96.768 ms in transitions alone. Both calculations exclude initial descriptor preparation, release and the loop body. Once the pages are visible, ordinary loads and stores have their usual instruction costs. Direct processing also saves the permanent buffer that a copy might need.

A cached ordinary veneer around each of sixteen small operations adds about 4.70 ms relative to sixteen direct calls. If the same operations can run inside one overlay activation, pay the outer crossing once and call its local helpers within the overlay. Compare the linked map before choosing that placement. A larger permanent call closure, an extra zone or another prepared descriptor consumes a different budget.

Masked time and total elapsed time answer different questions. For example, 763 masked T-states amount to 76.3 µs during the measured OPEN. Summing masked instruction times across a whole call does not establish the longest uninterrupted mask interval or the latency of an NMI.

### Recording a useful cost

Choose an operation whose completion matters to the user. For a file reader, retain the actual byte count and cache state. For buffered output, include the required flush. For graphics, distinguish submission from completion at the VDP. For playback, time the interval until a complete decoded page is published. Add the longest intervening foreground work when comparing the result with available buffered time.

Record the kit and image, board or peer model, clock, interrupt conditions, request size, destination interval and cache preparation. Capture several cold and warm trials and keep the largest observed time with the workload that produced it. Chapter 11 describes the refill counters and their limitations. A developer with those measurements can judge whether to change data placement, batch more work per crossing, or leave the code alone.

For a board-side comparison, build the checkout’s `UserSoftware/SDBench` and run `sdbench /fs/BENCH.BIN` against a nonempty file of up to 4 MiB. Normal mode makes forward passes at logical request sizes from 128 through 4,096 bytes. Each sample brackets one SDK `read`, subtracts the calibrated timer-sampling cost and leaves checksumming outside the timed interval. Compare its latency distribution across sizes and verify the pass checksums. The provider may split a 4,096-byte request into 512-byte controller operations. This experiment measures the public FILE path on your system and uses a different boundary from the architecture probes above.
