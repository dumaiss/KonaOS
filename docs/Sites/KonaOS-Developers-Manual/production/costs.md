# A | Crossing and transfer costs

A 512-byte read has a price only after you say where the bytes are coming from and where they are going. In the measured uncached 512-byte read, page zero and high memory each took 66,572 T-states. Both destinations were eligible for direct receive into a captured caller page. A cache-populating miss does extra work that matters when the next audio page is almost due.

### Reading the measurements

The figures come from **Crossing and transfer costs** in the KonaOS architecture documentation (`docs/architecture.md`). They were recorded with simulator peripheral peers at 10 MHz. Raw probes span RST 20h or RST 30h through return with maskable interrupts disabled. The SDK probes include their wrapper through return. Device waits follow the simulated peer. Use these observations to compare paths, then measure the intended board, medium and interrupt load for a deadline.

One Z80 T-state lasts 0.1 µs at 10 MHz. Divide a T-state count by 10,000 to obtain milliseconds. TIMER counts in chapter 11 use a different unit, 25.6 µs per count. All times below are rounded to the displayed precision. Each total already includes the work performed inside its measured boundary.

@plate refill-cost

### Gate, file and object transfers

| Operation and destination | State or request | T-states | Time at 10 MHz |
| --- | --- | ---: | ---: |
| Unassigned syscall | Gate round trip | 1,366 | 0.1366 ms |
| Null channel call | Provider change | 1,901 | 0.1901 ms |
| Null channel call | Provider already resident | 1,860 | 0.1860 ms |
| FILE to page zero | 512 B, handle ring hit | 16,900 | 1.6900 ms |
| FILE to page zero | 512 B, block-cache hit | 20,380 | 2.0380 ms |
| FILE to page zero or high memory | 512 B, uncached stream | 66,572 | 6.6572 ms |
| FILE to high memory | 512 B, cache-populating miss | 89,946 | 8.9946 ms |
| XMEM to caller | 512 B within one high logical page, after FILE | 16,688 | 1.6688 ms |
| Caller to XMEM | 512 B within one high logical page, after FILE | 16,695 | 1.6695 ms |
| XMEM to caller | 512 B crossing a logical page, after FILE | 18,137 | 1.8137 ms |
| Caller to XMEM | 512 B crossing a logical page, after FILE | 18,143 | 1.8143 ms |
| SDK fread | 8 × 512 B, block-cache hit | 147,955 | 14.7955 ms |
| SDK fread | 8 × 512 B, cache-populating miss | 687,979 | 68.7979 ms |

A ring hit consumes bytes already retained for the reading handle. A provider block-cache hit skips controller I/O and delivers bytes to the application. On an eligible uncached stream the provider receives into a captured caller page through an unused DATA window. Other buffers use the ordinary staged path. Populating the cache also retains bytes for future reads. Adding the null call time to the FILE total would charge part of the same crossing twice.

The two SDK reads delivered 4 KiB apiece. Dividing payload by measured duration gives approximately 270 KiB/s on the cache-hit path and 58.1 KiB/s on the populating miss. These are effective rates for the entire measured call. For a 20 ms refill deadline, the hit leaves about 5.2 ms and the miss exceeds the budget by about 48.8 ms, before any decoding or drawing. Testing repeated reads of the same block would hide the more expensive case.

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
