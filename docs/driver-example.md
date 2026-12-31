# A driver from start to finish

This chapter writes a small complete driver. It gives the machine's second
serial port a name, `/dev/serial/1`, which any program can then open.

The board has the port, but KonaOS has no driver for it. The result is one C
file of 240 lines and one manifest. It grows in three stages, and each stage
runs:

1. [a byte goes out](#stage-1-a-byte-goes-out)
2. [data in both directions](#stage-2-data-in-both-directions)
3. [one program takes the port for itself](#stage-3-an-exclusive-owner)

**You need** the KonaOS source, SDCC 4.5, GNU Make and Python 3. An emulator is
enough to try it. [Driver development](driver-development.md) explains the
rules behind the steps.

The finished source is in [drivers/rs232](../drivers/rs232). It is not part of
the production image.

## The hardware

| Part | Task |
|---|---|
| SIO0 channel A | sends and receives; ports `20h` data, `21h` control |
| CTC channel 0 | clock for the baud rate; port `40h` |
| MAX202 | levels for the RS-232 connector |

The CTC divides 1.8432 MHz by 12. The SIO divides the result by 16:

```text
1,843,200 / 12 / 16 = 9600 baud
```

**Before you write a driver, check that nobody else uses the hardware.** The
other SIO channel is the console of the [`sio`](../drivers/sio) driver. The
[`timer`](../drivers/timer) driver uses CTC channels 2 and 3, and it writes the
vector base through port `40h` once at boot. Channel 0 itself is free.

## Decide the interface first

A driver serves a **protocol**: a set of numbered operations. If a protocol for
your kind of device exists, use it. Programs and libraries already know it.

There is one for serial ports, `KOS_CLASS_SERIAL` in
[protocol.h](../abi/kos/protocol.h):

| Operation | Does |
|---|---|
| `KSIO_OP_PUTC` | send one byte |
| `KSIO_OP_WRITE` | send a buffer |
| `KSIO_OP_POLL` | say whether a byte has arrived |
| `KSIO_OP_GETC` | fetch one byte |
| `KSIO_OP_READ` | fetch what has arrived |
| `KSIO_OP_INFO` | give ports and baud rate |

The console port is instance 0 of this class. The new port becomes instance 1.
Nothing in the kernel has to change.

A device of a new kind needs more: a class and a type in `abi/kos`, the type
check in [dev.c](../kernel/vfs/dev.c), and the name in
[modpack.py](../tools/modpack.py). Do that only if no existing protocol fits.

## Five places

A driver consists of five entries in the source tree. If one is missing, the
build stops or the driver isn't there.

| File | Says |
|---|---|
| `drivers/rs232/rs232.c` | what the driver does |
| `drivers/rs232/rs232.json` | its name, entry points and publications |
| `config/residency.json` | where its code and variables go |
| `systems/rs232.json` | which image contains it |
| `Makefile` | how to build that image |

### The manifest

```json
{
  "schema": "kos-driver-1",
  "name": "rs232",
  "init": "rs232_init",
  "endpoints": [
    {
      "class": 1,
      "instance": 1,
      "version": 1,
      "dispatch": "rs232_dispatch",
      "flags": 0,
      "abi": "c"
    }
  ],
  "publishes": [
    {
      "path": "/dev/serial/1",
      "type": "SERIAL",
      "endpoint": { "class": 1, "instance": 1 },
      "object": 0
    }
  ],
  "depends": []
}
```

`"abi": "c"` makes the build write a small piece of assembly that turns the
registers of a call into a C structure. `depends` lists drivers that this one
calls. It calls none.

### The placement

`config/residency.json` gets two entries. The first, in `driver_objects`, lists
the object files of the driver:

```json
"rs232": ["drv_rs232"],
```

The second, in `objects`, places the file:

```json
"drv_rs232": {"source": "drivers/rs232/rs232.c", "place": "driver_small",
  "sections": ["_DRIVER_SMALL", "_DRIVER_STATE", "_DRIVER_SMALL_CONST"],
  "data": ["driver_state"],
  "compile": {"data": "_DRIVER_STATE", "const": "_DRIVER_SMALL_CONST"}},
```

`driver_small` is the code group of the small drivers. `driver_state` holds the
variables of all drivers. Both groups are visible while the driver runs, and
only then.

### The image

`systems/rs232.json` is a copy of `systems/production.json` with another `name`
and with `"rs232"` after `"joy"` in the list of drivers. The order matters: the
timer driver has to come first, because it prepares the CTC. One line in the
`Makefile` then builds the image into a folder of its own:

```make
$(eval $(call ACCEPTANCE_IMAGE,rs232,build-rs232,rs232,,))
```

The production image stays as it is while you work.

## Stage 1: a byte goes out

The ports are declared as C variables. SDCC turns each access into one `IN` or
`OUT` instruction. The names come from the board's header, so no port number
appears in the driver.

```c
#include "driver.h"
#include "kos/errno.h"
#include "kos/protocol.h"

#include "hardware.h"

static __sfr __at KOS_SIO0A_DATA rs232_data;
static __sfr __at KOS_SIO0A_CTRL rs232_ctrl;
static __sfr __at KOS_CTC0_PORT rs232_clock;
```

### Setting up the hardware

```c
/* 1.8432 MHz / 12 = 153600 Hz, which the SIO divides by 16. */
#define RS232_BAUD    9600u
#define RS232_DIVISOR 12u

/**
 * The channel after its reset: 8N1 at x16, receiver and transmitter on, RTS
 * and DTR on, interrupts and Wait/Ready off. Pairs of register and value.
 */
static const uint8_t rs232_setup[] = {
	KOS_SIO_WR0_CHANNEL_RESET,
	KOS_SIO_WR_SELECT_WR4, KOS_SIO_WR4_X16_1STOP_NOPARITY,
	KOS_SIO_WR_SELECT_WR3, KOS_SIO_WR3_RX8_NO_AUTO_ENABLES,
	KOS_SIO_WR_SELECT_WR5, KOS_SIO_WR5_TX8_DTR_RTS_ASSERT,
	KOS_SIO_WR_SELECT_WR1, KOS_SIO_WR1_INT_DISABLED
};

/**
 * Start the baud clock and program the channel. Foreground only; the caller
 * owns both devices.
 */
static void rs232_program(void)
{
	uint8_t i;

	rs232_clock = KOS_CTC_CTRL_CONTROL_WORD | KOS_CTC_CTRL_SOFT_RESET |
		      KOS_CTC_CTRL_TIME_CONSTANT | KOS_CTC_CTRL_MODE_COUNTER;
	rs232_clock = RS232_DIVISOR;
	for (i = 0u; i < sizeof(rs232_setup); ++i) {
		rs232_ctrl = rs232_setup[i];
	}
}
```

The SIO table starts with a reset, so the driver finds the channel in a known
state after a warm start too. The last pair turns off interrupts and the
Wait/Ready function. The latter shares the CPU's WAIT line with other devices
and must stay off.

`rs232_init` runs once, at boot, with interrupts off:

```c
/** Set up the hardware once at boot. Return 0: the driver cannot fail. */
uint8_t rs232_init(const struct driver_boot *boot)
{
	(void)boot;
	rs232_program();
	return 0u;
}
```

A result other than 0 stops the boot, because every driver in the image counts
as required. If your device may be absent, return 0 and refuse the operations
instead.

### Sending

```c
/**
 * Send one byte after a bounded wait for the transmitter. Return 0, or
 * -KOS_ETIMEDOUT without sending.
 */
static int16_t rs232_put(uint8_t byte)
{
	uint16_t timeout = KOS_SIO_TX_TIMEOUT;

	while ((rs232_ctrl & KOS_SIO_TX_READY) == 0u) {
		if (--timeout == 0u) {
			return (int16_t)-KOS_ETIMEDOUT;
		}
	}
	rs232_data = byte;
	return 0;
}
```

**Every wait in a driver needs a limit.** No other program runs while a driver
works. An endless wait for a device that does not answer would stop the whole
machine.

### The handler

Every call arrives in one function. `r->op` is the operation, `r->de` the first
argument, and the result goes back to the program. Errors are negative.

```c
/**
 * KSIO_OP_INFO's record: no direct I/O, the two ports and the baud rate,
 * little-endian.
 */
static const uint8_t rs232_info[KSIO_INFO_SIZE] = {
	0u, KOS_SIO0A_DATA, KOS_SIO0A_CTRL,
	(uint8_t)(RS232_BAUD & 0xFFu), (uint8_t)(RS232_BAUD >> 8), 0u, 0u
};

/** Answer KSIO_OP_INFO: copy the record to the request's OUT buffer. */
static int16_t rs232_tell(struct kos_request *r)
{
	int16_t result;

	if ((KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) == 0u ||
	    KOS_REQ_LENGTH(r) < KSIO_INFO_SIZE) {
		return (int16_t)-KOS_EINVAL;
	}
	result = kos_copy_out(r->token, 0u, rs232_info, KSIO_INFO_SIZE);
	return result < 0 ? result : 0;
}
```

```c
/** Channel-call handler. Unknown operations and wrong buffers: EINVAL. */
int16_t rs232_dispatch(struct kos_request *r)
{
	if (r->op == KSIO_OP_PUTC) {
		return rs232_put((uint8_t)r->de);
	}
	if (r->op == KSIO_OP_INFO) {
		return rs232_tell(r);
	}
	return (int16_t)-KOS_EINVAL;
}
```

The driver must not use the address of the caller's buffer, because the caller's
memory isn't visible now. `kos_copy_out` copies into it. `r->token` stands for
the buffer and is valid only during this call.

> **Use `if`, not a long `switch`.** The first version had a `switch` with six
> cases. SDCC made a jump table of it, and the build refused the driver:
> `undeclared data directive in executable area`. The placement check does not
> accept data that it does not know in the middle of code.

### Trying it

```sh
make all sim-core KOS_JOBS=1    # programs and simulator
make rs232-image KOS_JOBS=1     # build-rs232/konaos.bin
```

The [client](../tests/rs232/rs232.c) binds the name and calls one operation
after another. The important part is short:

```c
handle = bind("/dev/serial/1", 0u, &type);

msg.op = KSIO_OP_PUTC;
msg.de = 'K';
msg.word = 0u;              /* no buffer */
result = kos_call(port, &msg);
```

A **loopback plug** connects the output of the port to its input, so that the
port hears itself. MAME has one built in:

```sh
mamepbitz zephyr80 -flash build-rs232/konaos.bin -carddir card -sio0a_rs232 loopback
```

Copy `build/sys/user/rs232.exe` to the `card` folder. Hold Escape at the start to
get the shell, and type `/fs/rs232.exe`. After stage 1:

```text
rs232: bind 0 type 1
rs232: info 0 00 20 21 80 25 00 00
rs232: putc 0
rs232: back 0
rs232: write -2
```

The name exists and the byte is sent. The driver cannot receive yet, so nothing
comes back, and it refuses `WRITE` with `-2`, `KOS_EINVAL`.

## Stage 2: data in both directions

```c
/** Return one received byte, or -KOS_EAGAIN when there is none. */
static int16_t rs232_get(void)
{
	if ((rs232_ctrl & KOS_SIO_RR0_RX_AVAILABLE) == 0u) {
		return (int16_t)-KOS_EAGAIN;
	}
	return (int16_t)rs232_data;
}
```

A buffer travels in pieces through a small array of the driver:

```c
/** The copy between the caller's buffer and the ports, one piece at a time. */
#define RS232_BATCH 32u
static uint8_t rs232_batch[RS232_BATCH];

/**
 * Send the request's IN buffer. Return the bytes sent, or the error when
 * nothing was sent.
 */
static int16_t rs232_write(struct kos_request *r)
{
	uint16_t length = KOS_REQ_LENGTH(r);
	uint16_t done = 0u;

	while (done < length) {
		uint16_t part = length - done;
		uint8_t i;
		int16_t result;

		if (part > RS232_BATCH) {
			part = RS232_BATCH;
		}
		result = kos_copy_in(r->token, done, rs232_batch, part);
		for (i = 0u; result >= 0 && i < (uint8_t)part; ++i) {
			result = rs232_put(rs232_batch[i]);
			if (result >= 0) {
				++done;
			}
		}
		if (result < 0) {
			return done != 0u ? (int16_t)done : result;
		}
	}
	return (int16_t)done;
}
```

`kos_copy_in` refuses a buffer that isn't there or is too short. When a transfer
fails half-way, the function returns the number of bytes that are really gone,
not the error. The caller can then continue at the right place.

`READ` never waits. It returns what the receiver holds, often nothing:

```c
/**
 * Copy what the receiver holds to the request's OUT buffer. Return the
 * count, 0 when nothing has arrived.
 */
static int16_t rs232_read(struct kos_request *r)
{
	uint16_t length = KOS_REQ_LENGTH(r);
	uint8_t count = 0u;
	int16_t byte;

	while (count < RS232_BATCH && count < length) {
		byte = rs232_get();
		if (byte < 0) {
			break;
		}
		rs232_batch[count++] = (uint8_t)byte;
	}
	return count == 0u ? 0
			   : kos_copy_out(r->token, 0u, rs232_batch, count);
}
```

The handler gets four more operations. It also checks the direction of the
buffer:

```c
/** Channel-call handler. Unknown operations and wrong buffers: EINVAL. */
int16_t rs232_dispatch(struct kos_request *r)
{
	uint8_t op = r->op;

	if (op == KSIO_OP_PUTC) {
		return rs232_put((uint8_t)r->de);
	}
	if (op == KSIO_OP_WRITE && (KOS_REQ_DIR(r) & KOS_IPC_DIR_IN) != 0u) {
		return rs232_write(r);
	}
	if (op == KSIO_OP_POLL) {
		return (rs232_ctrl & KOS_SIO_RR0_RX_AVAILABLE) != 0u;
	}
	if (op == KSIO_OP_GETC) {
		return rs232_get();
	}
	if (op == KSIO_OP_READ && (KOS_REQ_DIR(r) & KOS_IPC_DIR_OUT) != 0u) {
		return rs232_read(r);
	}
	if (op == KSIO_OP_INFO) {
		return rs232_tell(r);
	}
	return (int16_t)-KOS_EINVAL;
}
```

Now the data comes back:

```text
rs232: putc 0
rs232: back 1 K
rs232: write 3
rs232: back 3 ona
rs232: empty 0 -9 0
rs232: wrong -2 -2
rs232: hold -7
```

`empty` is the answer without data: `POLL` 0, `GETC` `-9` (`KOS_EAGAIN`) and
`READ` 0. `wrong` passes a buffer in the wrong direction and an unknown
operation.

### What the numbers mean for a program

The port has no memory beyond the three bytes in the SIO. At 9600 baud a byte
arrives every 1.04 ms, so the receiver is full after about 3 ms. A turn of
another program lasts 19.2 ms.

- **Sending** works at any time. But a call of 32 bytes takes 33 ms, and no other
  program runs meanwhile. Send long texts in short pieces.
- **Receiving** loses bytes if the program does not fetch them in time. That is
  why a program can take the port for itself.

## Stage 3: an exclusive owner

A program that binds a name with `KOS_BIND_EXCLUSIVE` wants the device alone. The
kernel asks the driver with the operation `KOS_OP_ACQUIRE`. It reports the end
with `KOS_OP_RELEASE`, even if the program was stopped. The manifest has to say
that the driver wants to know:

```json
"flags": 0,
"release": true,
```

Without this line the kernel refuses the exclusive binding with `-7`,
`KOS_ENOTSUP`. That was the last line of stage 2.

```c
/** The port belongs to the holder of an exclusive channel. */
static uint8_t rs232_held;

/**
 * The operations that begin and end an exclusive hold. Only the nucleus may
 * send them. The end of the hold sets the port up again and empties the
 * receiver, because the holder may have left both in any state.
 */
static int16_t rs232_hold(struct kos_request *r)
{
	uint8_t i;

	if (r->caller != KOS_IPC_CALLER_PROVIDER) {
		return (int16_t)-KOS_EINVAL;
	}
	if (r->op == KOS_OP_ACQUIRE) {
		if (rs232_held != 0u) {
			return (int16_t)-KOS_EBUSY;
		}
		rs232_held = 1u;
		return 0;
	}
	if (r->op == KOS_OP_RELEASE) {
		if (r->de != 0u) {
			rs232_program();
			for (i = 0u; i < 4u; ++i) {
				(void)rs232_get();
			}
			rs232_held = 0u;
		}
		return 0;
	}
	return (int16_t)-KOS_EINVAL;
}
```

Three details matter:

- **Only the kernel may send these operations.** A program could otherwise end
  the hold of another one. The kernel's calls carry
  `KOS_IPC_CALLER_PROVIDER`.
- `RELEASE` also comes when an ordinary handle is closed. Only `DE` other than 0
  means the end of the exclusive hold.
- The owner may have changed the baud rate or the mode. The driver therefore
  sets everything up again at the end.

While the port is held, its ports belong to the owner. The driver doesn't touch
them for anybody, and answers as the console driver does:

```c
/**
 * Answer a data operation while the port is held, without touching it:
 * output counts as sent, and no input is there.
 */
static int16_t rs232_absent(struct kos_request *r)
{
	if (r->op == KSIO_OP_WRITE) {
		return (int16_t)KOS_REQ_LENGTH(r);
	}
	return r->op == KSIO_OP_GETC ? (int16_t)-KOS_EAGAIN : 0;
}
```

The handler asks for this before anything else:

```c
	if (op >= KOS_OP_SUBSCRIBE) {
		return rs232_hold(r);
	}
	if (rs232_held != 0u && op <= KSIO_OP_READ) {
		return rs232_absent(r);
	}
```

The record of `INFO` now begins with `KSIO_CAP_DIRECT_IO`. This tells the owner
that it may use the ports directly.

![The client after stage 3, in the emulator with a loopback plug.](images/rs232-loopback.png)

## Test it

[test_rs232.py](../tests/test_rs232.py) boots the image in the simulator, with a
model of the port and a loopback. It compares every line of the client and also
looks at the hardware side:

- the bytes on the wire are `Kona!`, so nothing was sent while the port was held
- no byte was written before the transmitter was ready
- the registers and the clock have the right values at the end

```sh
python3 -m unittest tests.test_rs232
```

When you write a test for your own driver, cover these five:

| Case | Here |
|---|---|
| the normal way | `putc`, `write`, `back` |
| nothing there | `empty` |
| a wrong call | `wrong` |
| two owners | `second -4` |
| after the owner | `after`, `back 1 !` |

The two lists of drivers in
[test_source_layout.py](../tests/test_source_layout.py) also need the new name.

| Checked | Where |
|---|---|
| all three stages build and give the output shown | simulator |
| stages 2 and 3 with the loopback plug | MAME |
| a real serial port | **not yet** |

## What it costs

| Stage | Code and constants | Variables |
|---|---:|---:|
| 1 | 203 bytes | 0 |
| 2 | 651 bytes | 32 |
| 3 | 753 bytes | 33 |

The build adds a few bytes for the assembly entry.

## Where it ends

**No interrupts.** With them the driver could collect input in a larger buffer
and wake a program. KonaOS 1.0 has no entry for the SIO in its vector table: only
CTC channels 0, 2 and 3 have one. `irq_claim` with `KOS_IRQ_SIO0` would succeed,
but the interrupt would never reach the handler. The entry itself exists in
[entry.asm](../kernel/irq/entry.asm); [init.asm](../kernel/irq/init.asm) would have
to put it into the table. The handler must also be listed under `roots` in
`config/residency.json`.

**No waiting on this port.** `kos_wait_any` with `KOS_EV_INPUT` watches the
keyboard and the console line. If the second port were a program's standard
input, KonaOS would watch the wrong line. Ask with `KSIO_OP_POLL` instead.

**One baud rate.** The owner of an exclusive hold can program another one
directly. A new operation in the protocol would be the clean way.

## If something goes wrong

| You see | Look at |
|---|---|
| `undeclared data directive in executable area` | a `switch` with many cases, or a table in the code area |
| the boot stops with `endpoint` or `publication` | the class and instance, or the path, is taken |
| the boot stops with `invalid` | the manifest and the names of the functions |
| `bind` returns `-5` | the image has no such driver: check `systems/rs232.json` |
| `KOS_BIND_EXCLUSIVE` returns `-7` | `"release": true` is missing in the manifest |
| nothing is sent | the clock: does the CTC channel run? |
| the first bytes are right, later ones missing | the program fetches them too slowly |

## Next steps

- [Driver development](driver-development.md): all rules for handlers, buffers and
  peers
- [Devices](devices.md): the other drivers and how they share hardware
- [Driver manifests](../drivers/manifests.md): the drivers of the system
