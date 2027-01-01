# Measurements

How fast KonaOS 1.0.0 reacts, and what its calls cost. Measured on 30 December 2026 with the image of commit `76da9b3`, in the simulator at 10 MHz.

**The simulator does not imitate the delays of the card and of the IOC.** Processor time is exact. Everything that reads or writes the card takes longer on the board, so measure there before you promise a time for loading.

## What a user notices

Milliseconds from the event until the screen first changes, and until everything is drawn. "Beside a computing program" means that a second program calculates without ever pausing.

### Desktop

| Action | Alone: first / all | Beside a computing program: first / all |
|---|---:|---:|
| list, next row | 41 / 94 | 73 / 149 |
| list, next page | 42 / 295 | 68 / 496 |
| a button looks pressed | 23 / 23 | 45 / 45 |
| the button is released and the program answers | 19 / 97 | 50 / 203 |
| a menu opens | 27 / 104 | 52 / 169 |
| menu, next line | 21 / 30 | 33 / 43 |
| a menu closes | 18 / 19 | 18 / 20 |
| maximize or restore a window | 27 / 556 | 47 / 802 |
| start of the widget gallery, a program of 34 KB | 14 / 1690 | 44 / 2809 |
| a folder with 40 files opens | 39 / 1404 | |

The lists and buttons are those of the widget gallery. The button times are for a window that is already in front: the first click on another window also has to bring it forward. A folder shows its names first, and the sizes follow.

### Pointer

Milliseconds from a movement of the mouse until the pointer moves, 30 movements each:

| While | Median | Slowest |
|---|---:|---:|
| nothing else runs | 14 | 17 |
| another program computes | 37 | 39 |
| a list scrolls | 34 | 159 |
| a list scrolls and another program computes | 36 | 167 |
| the shell writes | 45 | 63 |

### Shell

| Action | First / all, ms |
|---|---:|
| start from the desktop | 17 / 1037 |
| a letter appears | 16 / 16 |
| `help` | 17 / 103 |
| an unknown command, until the next prompt | 43 / 52 |
| `exit`, until the desktop is complete | 17 / 418 |

### Hourglass

The pointer is an hourglass from about 50 ms after the choice until the program shows its first window or text, for at most ten seconds.

| Program | Hourglass ends after |
|---|---:|
| shell | 834 ms |
| widget gallery | 1366 ms |

## What calls cost

T-states of the processor, with interrupts off. One T-state is 0.1 µs at 10 MHz. [Crossing and transfer costs](architecture.md#crossing-and-transfer-costs) explains the paths and the conditions. A repeated measurement gives exactly the same number.

### Kernel, files and memory objects

| Operation | State or request | T-states | Time |
|---|---|---:|---:|
| unassigned syscall | there and back | 1,421 | 0.142 ms |
| null channel call | provider change | 2,036 | 0.204 ms |
| null channel call | provider already resident | 1,995 | 0.200 ms |
| SOUND write | 32 bytes | 8,664 | 0.866 ms |
| FILE read, 512 bytes | handle ring hit | 17,124 | 1.712 ms |
| FILE read, 512 bytes | block-cache hit | 20,587 | 2.059 ms |
| FILE read, 512 bytes | uncached stream | 67,052 | 6.705 ms |
| FILE read, 512 bytes | uncached stream, buffer crosses a page | 84,936 | 8.494 ms |
| FILE read, 512 bytes | miss that fills the cache | 90,423 | 9.042 ms |
| FILE read, 4,096 bytes in one request | block-cache hit | 128,457 | 12.846 ms |
| FILE read, 4,096 bytes in one request | miss that fills the cache | 682,822 | 68.282 ms |
| XMEM read, 512 bytes | within one page | 16,800 | 1.680 ms |
| XMEM read, 512 bytes | crosses a page | 18,467 | 1.847 ms |
| XMEM write, 512 bytes | within one page | 20,086 | 2.009 ms |
| XMEM write, 512 bytes | crosses a page | 21,753 | 2.175 ms |

### SDK

| Operation | State | T-states | Time |
|---|---|---:|---:|
| `fread`, 8 × 512 bytes | block-cache hit | 186,920 | 18.692 ms |
| `fread`, 8 × 512 bytes | miss that fills the cache | 831,728 | 83.173 ms |
| `fwrite`, 8 × 512 bytes | | 867,114 | 86.711 ms |
| `fclose` after it | | 45,215 | 4.522 ms |

`fread` delivers about 214 KiB per second from the cache and about 48 KiB per second without it. The SDK splits a transfer into requests of at most 512 bytes. This costs time, but other programs get their turn between the requests.

### Mapping transitions

| Transition | T-states | of these with interrupts off | Time |
|---|---:|---:|---:|
| DATA OPEN, two pages | 915 | 861 | 91.5 µs |
| DATA REPLACE, two pages | 1,092 | 1,038 | 109.2 µs |
| DATA CLOSE to the view before, two pages | 1,046 | 992 | 104.6 µs |
| DATA CLOSE to the program's own pages, two pages | 1,130 | 1,076 | 113.0 µs |
| CODE ENTER, first segment | 1,142 | 1,088 | 114.2 µs |
| CODE ENTER above another segment | 1,187 | 1,133 | 118.7 µs |
| CODE LEAVE to the segment before | 1,268 | 1,214 | 126.8 µs |
| CODE LEAVE to the program's own code | 1,264 | 1,210 | 126.4 µs |
| banked veneer, cached, more than a direct call | 2,711 | 2,298 | 271.1 µs |
| ordinary veneer, cached, more than a direct call | 3,095 | 2,298 | 309.5 µs |

## Measure again

`python3 tests/perf_os_sdk.py --output FILE` writes the kernel and SDK costs. `make transitions_test` measures the transitions and compares them with their limits. On the board, `UserSoftware/SDBench` measures reads from the card.
