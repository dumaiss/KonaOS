/* KonaOS versioned driver protocols (public ABI).
 *
 * A resident driver exports endpoints; a client reaches one with the
 * channel call of abi/kos/ipc.h (a bound handle, the operation and two
 * argument words in registers, and one optional buffer per call).  This
 * header is layer 3 of the ABI (architecture 6.1): the operation numbers,
 * the register and record layouts and the buffer conventions of the
 * device-facing drivers:
 *
 *   console   class 6, instance 0: buffered WRITE, READ, GETC, POLL
 *   HID       class 4, instance 0: translated text input
 *   video     class 2, instance 0: the seven VIDEO operations and
 *                                  the character-output path
 *   serial    class 1, instance 0: SIO0/B character input and output
 *   IOC       class 5, instance 0: the command/reply lane, the bulk
 *                                  lanes and the semantic status word
 *   timer     class 10, instance 0: the monotonic clock
 *   sound     class 9, instance 0: the sound card's lifecycle, its
 *                                  description and batched writes
 *   joy       class 12, instance 0: the game controllers' latch bytes
 *
 * The FILE protocol (type KOS_TYPE_FILE) and the filesystem-namespace
 * protocol (type KOS_TYPE_FS) are the file language: the ROMFS
 * provider serves `/system`, the build's filesystem driver (IOC-FAT)
 * serves `/fs`, and both answer through the same operation numbers.
 *
 * Every driver carries protocol version KOS_PROTOCOL_VERSION (the
 * endpoint's registered version).  Classes 1-5 are the device classes;
 * class 6 is the console driver, which is not a device class.
 *
 * Register conventions (the channel call, abi/kos/ipc.h): a call is
 * B = the operation number below, C = the handle's object, DE and HL two
 * argument words, IY the buffer word (length, direction, forward) with IX
 * the buffer; the reply is HL = the signed result (negative = -errno), DE
 * and BC two reply words.  A handler receives the call with A = the
 * caller (a process id, or 80h | the calling endpoint, 80h itself for the
 * nucleus) and IX = the request token.  The rule every operation below
 * follows:
 *
 *   - a protocol word (a byte value, operation, offset or position) goes in
 *     DE, a second one in HL;
 *   - a caller buffer is the request's buffer, whole: its length is the
 *     transfer length, its direction the operation's (IN for WRITE-style,
 *     OUT for READ-style and for any record larger than the reply words);
 *   - a small reply (up to four bytes) comes back in DE then BC.
 *
 * A handler reaches the caller's buffer only through the request token
 * (kos_copy_in, kos_copy_out and the other token services in
 * drivers/include/driver.h), so a driver never names a caller address.  A
 * request may be forwarded whole down a call chain (KOS_IPC_BUF_FORWARD):
 * one WRITE moves a whole transfer through the console and its output
 * driver in one call, and the IOC command exchange carries a whole request
 * and returns the whole reply in one call.
 *
 * Driver-to-driver data movement: drivers pass the *driver-domain*
 * address of a buffer they own (in the shared driver state) in a reply or
 * a direct-form request, and the receiving driver reads or copies it in
 * place.  This is the documented convention of the resident driver
 * domain; application buffers are never named this way.
 */

#ifndef KOS_PROTOCOL_H
#define KOS_PROTOCOL_H

#include "kos/types.h"

/* The one protocol version every driver in this header registers. */
#define KOS_PROTOCOL_VERSION 1u

/* Driver classes (endpoint lookup key; see the header comment). */
#define KOS_CLASS_SERIAL  1u
#define KOS_CLASS_VIDEO   2u
#define KOS_CLASS_BLOCK   3u /* reserved: the future block driver */
#define KOS_CLASS_HID     4u
#define KOS_CLASS_IOC     5u
#define KOS_CLASS_CONSOLE 6u
#define KOS_CLASS_FILE    7u /* the file driver: FILE objects and the
                              * filesystem-namespace provider behind /fs */
#define KOS_CLASS_SOUND   9u  /* the sound card (type KOS_TYPE_SOUND) */
#define KOS_CLASS_TIMER   10u /* the timer: the monotonic clock (type
                               * KOS_TYPE_TIMER) */
#define KOS_CLASS_MOUSE   11u /* the mouse, served by the HID driver
                               * (type KOS_TYPE_MOUSE) */
#define KOS_CLASS_JOY     12u /* the game controllers (type
                               * KOS_TYPE_JOY) */

/* The instance every device-facing driver registers (one instance). */
#define KOS_CLASS_INSTANCE 0u

/**
 * Common endpoint lifecycle operations.  The nucleus sends them as nucleus
 * calls in register form (caller A = 80h), never a client: C = the object,
 * no buffer.  A nonzero HL result is ignored for RELEASE.
 *
 *   SUBSCRIBE  DE = the subscription for NOTIFY on a channel naming the
 *              object; only to an endpoint that declares events.  DE = 0
 *              unsubscribes: on NOTIFY's unsubscribe, and when a channel
 *              that subscribed is released (unbind or exit), whether or
 *              not other channels still name the object.  HL = 0 or a
 *              negative errno.
 *   ACQUIRE    DE = 0: the exclusive hold an exclusive bind takes once its
 *              channel row is reserved.  HL = 0 or -KOS_EBUSY.  Only one
 *              channel holds an object exclusively; ordinary channels
 *              coexist with the holder, and the device gates what only the
 *              holder may do.
 *   RELEASE    DE = 1 when an exclusive channel goes (the hold ends, other
 *              channels may remain); DE = 0 when the last channel naming
 *              the object goes, and for an object opened and never bound.
 */
#define KOS_OP_SUBSCRIBE 0xFDu
#define KOS_OP_ACQUIRE 0xFEu
#define KOS_OP_RELEASE 0xFFu

/* --- console driver (class KOS_CLASS_CONSOLE) ---------------------------
 *
 * The console composes the boot's input and output drivers (HID or SIO
 * input, V9958 or SIO output, chosen by the build) behind one endpoint.
 * It is the endpoint the SDK console stubs and the
 * monitor use; the early console and the panic path do not depend on it.
 *
 *   KCONSOLE_OP_WRITE (0)  IN buffer: the bytes to write.  Returns the
 *                          bytes written (0..length).
 *   KCONSOLE_OP_READ  (1)  OUT buffer: up to its length.  Non-blocking
 *                          drain: returns the bytes transferred, 0 when
 *                          nothing is pending.
 *   KCONSOLE_OP_GETC  (2)  returns the driver byte/status; the console
 *                          direct helper narrows high-bit bytes to int8,
 *                          so use READ for unambiguous bytes0..255.
 *   KCONSOLE_OP_POLL  (3)  returns 1 when input is pending, else 0.
 *   KCONSOLE_OP_PUTC  (4)  E = byte: one output byte, no buffer;
 *                          returns the count (1) or a negative error.
 *                          The buffer-free single-byte form; SDK putchar
 *                          instead appends to its buffered WRITE path.
 *   KCONSOLE_OP_RESET (5) attempts output reset and bounded HID flushing.
 *                          Rescue ownership/tee are retained; while SERIAL
 *                          owns input the HID queue remains. Continuous input
 *                          can exceed the bounded flush, so no empty-queue
 *                          guarantee follows. Returns backend result.
 *   KCONSOLE_OP_RENDER (6) IN buffer: one kos/console_render.h command
 *                          stream (the whole buffer), bounded by the
 *                          reported grid; returns its byte length or a
 *                          negative error.
 *   KCONSOLE_OP_INFO  (7)  OUT buffer of at least KCONSOLE_INFO_SIZE
 *                          bytes: receives a struct kconsole_info
 *                          (kos/console_render.h), the text grid and what
 *                          the console supports.  Returns 0.
 *
 * The console forwards each operation whole to the driver its build
 * selected: the registers unchanged and the caller's buffer as a forward
 * (KOS_IPC_BUF_FORWARD) of its own request.
 *
 * The grid is the console's, not an ABI constant: a program asks.  The
 * attribute bits are the `attr` values a render record may use (bit 0
 * reverse); INVERT is the normal/reverse exchange only.
 */
#define KCONSOLE_OP_WRITE 0u
#define KCONSOLE_OP_READ  1u
#define KCONSOLE_OP_GETC  2u
#define KCONSOLE_OP_POLL  3u
#define KCONSOLE_OP_PUTC  4u
#define KCONSOLE_OP_RESET 5u
#define KCONSOLE_OP_RENDER 6u
#define KCONSOLE_OP_INFO  7u

/* The INFO record, struct kconsole_info, is kos/console_render.h's. */

/* --- HID input driver (class KOS_CLASS_HID) -----------------------------
 *
 * Translated text input from the IOC-attached keyboard: the fetch-on-
 * doorbell engine and its local ring, with the SIO fallback supplied by
 * the console composition, not by this driver.
 *
 *   KHID_OP_READ_TEXT (0)  OUT buffer: up to its length.  Returns the
 *                          bytes transferred (0 when the ring is
 *                          empty), or a negative error.
 *   KHID_OP_POLL      (1)  returns 1 when a byte is buffered or a fetch
 *                          delivered one, else 0.
 *   KHID_OP_GETC      (2)  returns one byte (0..255) or -KOS_EAGAIN.
 *   KHID_OP_READY     (3)  returns 1 when the engine's IOC dependency is
 *                          present and its link is up, else 0.  It is a
 *                          status report: the console is chosen by the
 *                          build and does not probe it.
 */
#define KHID_OP_READ_TEXT 0u
#define KHID_OP_POLL      1u
#define KHID_OP_GETC      2u
#define KHID_OP_READY     3u

/* --- mouse (class KOS_CLASS_MOUSE, type KOS_TYPE_MOUSE) -----------------
 *
 * The controller's mouse, forwarded by the HID driver: motion and
 * presses since the last read.  Position, clamping and scaling are the
 * client's (the SDK's `mouse_track`).
 *
 *   KMOUSE_OP_READ (0)  OUT buffer of at least KMOUSE_REPORT_LEN bytes.
 *                       Returns 0 with the report in its bytes 0..8, in
 *                       the controller's layout:
 *                         byte 0    flags (KMOUSE_FLAG_*); 0 means no
 *                                   mouse
 *                         byte 1    buttons held (KMOUSE_BUTTON_*)
 *                         byte 2    buttons pressed since the last read
 *                         bytes 3-4 dx, 5-6 dy (+dy is down), 7-8 wheel:
 *                                   signed 16-bit little-endian motion
 *                                   since the last read
 *                       or a negative error (-KOS_EIO for a malformed
 *                       controller reply).  A controller that does not
 *                       serve the mouse, a down link, and the backoff
 *                       after a transport failure answer 0 with an
 *                       all-zero report.
 */
#define KMOUSE_OP_READ     0u
#define KMOUSE_REPORT_LEN  9u
#define KMOUSE_FLAG_MOUNTED 0x01u /* a second HID interface is mounted   */
#define KMOUSE_FLAG_DECODED 0x02u /* its reports decode as the mouse     */
#define KMOUSE_BUTTON_LEFT   0x01u
#define KMOUSE_BUTTON_RIGHT  0x02u
#define KMOUSE_BUTTON_MIDDLE 0x04u

/* --- game controllers (class KOS_CLASS_JOY, type KOS_TYPE_JOY) ----------
 *
 * The board's two controller latches: the IO controller decodes each USB
 * pad into a ColecoVision controller byte and keeps it in a latch the Z80
 * reads with IN.  The driver delivers the byte as the latch holds it,
 * active low, with no decoding (kos/joy.h in the SDK names the bits and
 * the keypad codes).  `/dev/input/joy/0` and `/1` are objects 0 and 1 of
 * the one endpoint; a call names its pad in E, because the handler does
 * not see the handle's object.  Both take and return registers only.
 *
 *   KJOY_OP_READ (0)  E = the pad (0 or 1, else -KOS_EINVAL).  Returns 0
 *                     with the raw latch byte in reply E (D = 0): one IN
 *                     from the pad's port.
 *   KJOY_OP_INFO (1)  Returns 0 with reply E = the pad count, D = pad 0's
 *                     port and C = pad 1's port (B = 0), each listed (FCh
 *                     and FFh on this board; the ABI does not assume a
 *                     pattern).  A program that reads every frame reads
 *                     the port itself (`joy_read`): a read changes
 *                     nothing, so no hold is needed.
 *
 * The endpoint declares no release notification, so an exclusive bind is
 * -KOS_ENOTSUP.
 */
#define KJOY_OP_READ    0u
#define KJOY_OP_INFO    1u
#define KJOY_PAD_MAX    2u /* the pads the driver serves             */
/* The retired frame form's INFO payload offsets, kept for the SDK until
 * IPCS-P5 converts its client. */
#define KJOY_INFO_COUNT 0u /* INFO payload offset: the pad count      */
#define KJOY_INFO_PORTS 1u /* INFO payload offset: pad 0's port       */

/* --- video driver (class KOS_CLASS_VIDEO) -------------------------------
 *
 * The V9958 driver: the seven VIDEO operations (KVIDEO_CTRL_WRITE
 * .. KVIDEO_RESET) and the character-output path the console composes.
 * A directly attached video chip implements "write control/register
 * bytes", "write VRAM data bytes", "write palette bytes", "write
 * indirect-register bytes", "present" and "reset"; it does not implement
 * packet types.
 *
 *   KVIDEO_OP_SEND  (0)  E = the VIDEO operation; the five streaming
 *                        operations take their payload as an IN buffer
 *                        (the whole buffer, nonempty).  PRESENT and RESET
 *                        take no buffer.  Returns 0 or a negative error.
 *   KVIDEO_OP_WRITE (1)  IN buffer: feeds the bytes to the terminal parser
 *                        and returns the bytes consumed.
 *   KVIDEO_OP_PUTC  (2)  E = byte: one terminal byte; returns 0.
 *   KVIDEO_OP_RESET (3) invokes display reset with retained font/expansion
 *                        mappings; it hides pointer and rebuilds console state.
 *                        No asset reload or transaction rollback is promised.
 *                        Returns0 or negative error.
 *   KVIDEO_OP_RENDER (4) IN buffer: the console render stream, forwarded
 *                        unchanged by the V9958 console composition.
 *   KVIDEO_OP_INFO  (5)  OUT buffer: receives the terminal's struct
 *                        kconsole_info (KCONSOLE_OP_INFO above).
 *   KVIDEO_OP_DIRECT_INFO (6) OUT buffer: receives a struct
 *                        kvideo_direct_info (kos/kvideo.h): the
 *                        backend, the capability flags and the ports the
 *                        program holding the object exclusively uses to
 *                        drive the hardware directly.  Served only to
 *                        the exclusive holder; any other caller gets
 *                        -KOS_EBUSY.  Returns 0.
 *   KVIDEO_OP_POINTER (7) no buffer: the pointer sprite over the
 *                        terminal.  HL = x (0..509), DE = y (0..207),
 *                        the pixel of the 510 x 208 text area under the
 *                        arrow's top-left hot spot; HL =
 *                        KVIDEO_POINTER_HIDE hides it (DE is then
 *                        ignored).  Out of range is
 *                        -KOS_EINVAL; while a program holds the object
 *                        exclusively, -KOS_EBUSY and no port is touched.
 *                        Served on any handle.  The pointer stays at its
 *                        screen pixel when the terminal scrolls; console
 *                        drawing keeps it visible; KVIDEO_OP_RESET and
 *                        KVIDEO_RESET hide it.  Returns 0.
 *
 * KVIDEO_RESET and KVIDEO_OP_RESET share the reset chain. Font/expansion
 * mappings are retained; reset does not reload assets from ROMFS.
 */
#define KVIDEO_OP_SEND  0u
#define KVIDEO_OP_WRITE 1u
#define KVIDEO_OP_PUTC  2u
#define KVIDEO_OP_RESET 3u
#define KVIDEO_OP_RENDER 4u
#define KVIDEO_OP_INFO  5u
#define KVIDEO_OP_DIRECT_INFO 6u
#define KVIDEO_OP_POINTER 7u

#define KVIDEO_POINTER_HIDE 0xFFFFu /* KVIDEO_OP_POINTER HL: hide        */

/* The VIDEO operations (the KVIDEO_OP_SEND argument; exact values,
 * not Virtual Drip packet numbers). */
#define KVIDEO_CTRL_WRITE     1u
#define KVIDEO_DATA_WRITE     2u
#define KVIDEO_DATA_BLOCK     3u
#define KVIDEO_PALETTE_WRITE  4u
#define KVIDEO_INDIRECT_WRITE 5u
#define KVIDEO_PRESENT        6u
#define KVIDEO_RESET          7u

/* --- serial driver (class KOS_CLASS_SERIAL) -----------------------------
 *
 * SIO0/B, the same channel as the early console, as a resident driver.
 * Polling-only: the SIO interrupt mode stays disabled, so this driver
 * owns no IRQ.
 *
 *   KSIO_OP_PUTC  (0)  E = byte; returns 0 or -KOS_ETIMEDOUT.
 *   KSIO_OP_WRITE (1)  IN buffer: writes the whole buffer; returns the
 *                      bytes written.
 *   KSIO_OP_POLL  (2)  returns 1 when a received byte is pending, else 0.
 *   KSIO_OP_GETC  (3)  returns one byte (0..255) or -KOS_EAGAIN.
 *   KSIO_OP_READ  (4)  OUT buffer: drains up to its length and returns
 *                      the count.
 *   KSIO_OP_INFO  (5)  on any handle: an OUT buffer of at least
 *                      KSIO_INFO_SIZE bytes receives the KSIO_INFO_*
 *                      record: the capability flags, the data port and
 *                      the control port (each listed: 22h and 23h on this
 *                      board, the ABI does not assume them contiguous)
 *                      and the baud rate, little-endian.
 *
 * The endpoint serves KOS_OP_ACQUIRE (the one exclusive hold; a second
 * is -KOS_EBUSY) and KOS_OP_RELEASE.  While the port is held its ports
 * are the holder's (KSIO_CAP_DIRECT_IO) and the driver touches none of
 * them for any caller: GETC answers -KOS_EAGAIN, POLL and READ 0, and
 * PUTC and WRITE are counted and dropped, answering as if sent.  The
 * hold's end rewrites the channel's setup (WR4, WR3, WR5 with RTS
 * asserted, WR1) and drains the receiver.
 */
#define KSIO_OP_PUTC  0u
#define KSIO_OP_WRITE 1u
#define KSIO_OP_POLL  2u
#define KSIO_OP_GETC  3u
#define KSIO_OP_READ  4u
#define KSIO_OP_INFO  5u
#define KSIO_INFO_FLAGS 0u /* INFO record offset: KSIO_CAP_* flags       */
#define KSIO_INFO_DATA  1u /* INFO record offset: the data port          */
#define KSIO_INFO_CTRL  2u /* INFO record offset: the control port       */
#define KSIO_INFO_BAUD  3u /* INFO record offset: the baud rate, u32 LE */
#define KSIO_INFO_SIZE  7u /* INFO record bytes                          */
#define KSIO_CAP_DIRECT_IO 0x01u /* the exclusive holder may IN and OUT */

/* --- IOC transport driver (class KOS_CLASS_IOC) -------------------------
 *
 * The command/reply lane and the bulk lanes of the Z80-to-MCU transport
 * (drivers/include/ioc.h owns the transport surface and its error
 * codes; drivers/include/ioc_protocol.h owns the command
 * vocabulary).  The driver owns the wire framing, sequence, CRC, lane
 * setup and the READY/DONE bulk admission; a client sees commands and
 * replies.  Arguments travel in registers (E/D = the command type and
 * DATA length, DE/HL words) and data in the request's buffer (IY).  A
 * provider caller without a buffer may instead name a driver-domain block
 * at HL (the direct form, below).
 *
 *   KIOC_OP_COMMAND     (0)  E = request type, D = request DATA length
 *                            (0..24); the DATA is the IN buffer's first D
 *                            bytes (or, direct form, the block at HL).  One
 *                            exchange with the controller.  On success:
 *                              reply DE = the 29-byte reply frame's
 *                                         driver-domain address (TYPE,
 *                                         STATUS, LENGTH, DATA[26]); in a
 *                                         `KOS_IOC_PHASES` build the read-
 *                                         path phase table's address
 *                                         follows it (bytes 29-30, the
 *                                         instrument's handshake)
 *                              reply BC = reply type | reply STATUS << 8
 *                            Returns 0 or a negative KIOC_E*.
 *                            The full request frame is 29 bytes; no
 *                            deployed request class exceeds 24 DATA
 *                            bytes.  An application reads the reply
 *                            through KIOC_OP_REPLY.
 *   KIOC_OP_REPLY       (1)  OUT buffer: DE = offset into the stored reply
 *                            frame (0..29); copies as many bytes as the
 *                            buffer holds (inside the frame) of the reply
 *                            KIOC_OP_COMMAND stored; returns the count.
 *   KIOC_OP_BULK_READ   (2)  Completes the admitted bulk read (1..512
 *                            bytes).  With an OUT buffer (its length is
 *                            the packet length) the driver receives into
 *                            its own block and copies the bytes to the
 *                            caller; in the direct form it receives DE
 *                            bytes straight into the block at HL.  Returns
 *                            the length or a negative KIOC_E*.
 *   KIOC_OP_BULK_WRITE  (3)  With an IN buffer (1..512 bytes, its length is
 *                            the packet length) the driver first copies
 *                            the caller's bytes into its block, then
 *                            writes them to the lane; in the direct form
 *                            it sends DE bytes straight from the block at
 *                            HL.  Returns the length or a negative KIOC_E*.
 *   KIOC_OP_STATUS      (4)  returns the semantic status word
 *                            (KIOC_STATUS_*).
 *   KIOC_OP_READY       (5)  returns 1 when the link is brought up and
 *                            no recovery is pending, else 0.  The
 *                            driver's init runs the bounded LINK_SYNC
 *                            bring-up once; the HID driver reports this
 *                            through KHID_OP_READY.
 *   KIOC_OP_COMMAND_READ (6) direct form only (provider callers): a
 *                            COMMAND (E = type, D = DATA length 0..20, HL =
 *                            the request block: DATA at 0, the capacity
 *                            word at KIOC_COMMAND_READ_CAPACITY, the buffer
 *                            word at KIOC_COMMAND_READ_BUFFER) and, when its
 *                            reply admitted an MCU-to-Z80 bulk phase, that
 *                            phase's receive in the same call, straight
 *                            into the buffer the block names (inside
 *                            6000h-DFFFh); an FS2_READ_RUN run is received
 *                            as its 512-byte packets, back to back (all of
 *                            them, or the error).  Before the first byte is
 *                            stored the READY must admit at most the
 *                            capacity, and echo the request's DATA 2-5 (the
 *                            FS2 offset) at its DATA 4-7; a READY that does
 *                            not is refused (-KOS_EINVAL) and the link
 *                            recovers before the next command.  The reply
 *                            is published as for COMMAND.  Returns the bulk
 *                            length, 0 when no bulk phase was admitted, or
 *                            a negative KIOC_E*.
 *
 *   KIOC_OP_RT_CLOCK    (7)  DE = rate in Hz (KOS_RT_RATE_MIN..
 *                            KOS_RT_RATE_MAX, abi/kos/rt.h), or 0 to
 *                            stop; L = the lane gap in microseconds, 0 for
 *                            KIOC_RT_GAP_US; H = guard microseconds, 0 for
 *                            KIOC_RT_GUARD_US.  Starts the
 *                            controller's RT clock: an NMI at that rate,
 *                            with both lanes' byte streams held from a
 *                            guard before each one (KIOC_RT_GUARD_US: the
 *                            host's receive FIFO drains) to the gap after
 *                            it, timed in the controller's hardware, so a
 *                            handler that finishes inside the gap never
 *                            overruns a receive FIFO.  Only the exclusive holder of
 *                            `/dev/rtclock` (object KIOC_RT_OBJECT) may
 *                            run it, and that hold's release stops it.
 *                            0, -KOS_EINVAL (no hold, a rate out of
 *                            range), -KOS_ENOTSUP (firmware without the
 *                            RT clock) or a negative KIOC_E*.
 *
 * The direct form (a provider caller, A >= 80h, with no buffer) names a
 * driver-domain block inside 6000h-DFFFh that stays visible under the IOC
 * driver's mapping (the shared driver state).  It is not an application
 * pointer; range validation grants no mapping.  Read errors may leave
 * partial data.  Bulk READ omits trailer CRC validation; WRITE completion
 * still needs matching status.
 */
#define KIOC_OP_COMMAND    0u
#define KIOC_OP_REPLY      1u
#define KIOC_OP_BULK_READ  2u
#define KIOC_OP_BULK_WRITE 3u
#define KIOC_OP_STATUS     4u
#define KIOC_OP_READY      5u
#define KIOC_OP_COMMAND_READ 6u
#define KIOC_OP_RT_CLOCK   7u
/* `/dev/rtclock`: the IOC endpoint's object 1, bound exclusively to own
 * the RT clock. */
#define KIOC_RT_OBJECT     1u
/* The default lane hold after each RT clock tick, and the fixed hold
 * before it, microseconds. */
#define KIOC_RT_GAP_US     16u
#define KIOC_RT_GUARD_US   10u
/* KIOC_OP_COMMAND_READ: the capacity word's and the buffer word's
 * offsets in the request block; below them the request DATA. */
#define KIOC_COMMAND_READ_CAPACITY 20u
#define KIOC_COMMAND_READ_BUFFER   22u

/* The frame geometry the IOC protocol moves (drivers/include/
 * ioc.h): TYPE, STATUS, LENGTH, DATA[26]. */
#define KIOC_PROTOCOL_FRAME_SIZE 29u
#define KIOC_PROTOCOL_FRAME_DATA 26u
/* The largest request DATA one KIOC_OP_COMMAND carries. */
#define KIOC_PROTOCOL_REQUEST_MAX 24u

/* --- timer driver (class KOS_CLASS_TIMER, type KOS_TYPE_TIMER) ----------
 *
 * The monotonic clock: CTC channel 2 runs as a 156.25 Hz tick (250
 * counts of 25.6 µs) and the driver's handler counts the ticks.  A bound
 * handle is the clock; the first two operations are stateless.  All three
 * take their arguments and results in registers except INFO, whose
 * eight-byte record goes to an OUT buffer.
 *
 *   KTIMER_OP_NOW  (0)  the reply DE holds the current count's low word
 *                       and BC its high word.  The count wraps after
 *                       about 30.5 hours; elapsed values use unsigned
 *                       subtraction.
 *   KTIMER_OP_INFO (1)  an OUT buffer of at least KTIMER_INFO_SIZE bytes
 *                       receives the clock constants: bytes 0..3 = counts
 *                       per 10 s and bytes 4..7 = counts per tick, both
 *                       little-endian.
 *   KTIMER_OP_EVENT (2) arm the driver's event timer (CTC channel 3) or
 *                       stop it: DE = the period's low word, HL its high
 *                       word, 0 = stop.  One subscription at a
 *                       time: a second subscribe, or an arm while the
 *                       timer runs, is -KOS_EBUSY; arming without a
 *                       subscription is -KOS_EINVAL.  The timer posts the
 *                       event at absolute deadlines (the period is exact
 *                       from count to count, whatever the count rate's
 *                       granularity), under signed-half-range modular scheduling assumptions. Arbitrary large
 *                       nonzero periods are accepted without proving those assumptions. The
 *                       channel stays off until an arm, and the handle's
 *                       release stops it; see docs/devices.md.
 *
 * The two constants below are the clock's fixed values: the count rate is
 * the 10 MHz system clock through the 256 prescaler (39,062.5 counts per
 * second), the tick rate is 156.25 Hz.
 */
#define KTIMER_OP_NOW   0u
#define KTIMER_OP_INFO  1u
#define KTIMER_OP_EVENT 2u
#define KTIMER_INFO_SIZE 8u

#define KOS_TIMER_COUNTS_PER_10S  390625u
#define KOS_TIMER_COUNTS_PER_TICK 250u

/* --- sound driver (class KOS_CLASS_SOUND, type KOS_TYPE_SOUND) ---------
 *
 * The SOUND protocol's operations, targets, capabilities and records are
 * in kos/ksound.h, which the SDK ships with its sound client. */
#include "kos/ksound.h"

/* --- FILE protocol (type KOS_TYPE_FILE) --------------------------------
 *
 * The filesystem object protocol (architecture 4.10 and 6.2, the file
 * language): `bind(path, flags)` yields a FILE handle and the operations
 * below act on the bound instance - the ROMFS provider in process for
 * `/system`, the selected filesystem driver for `/fs`.
 *
 * Instance identity: C of every operation names the bound instance (the
 * provider's object identity), which the nucleus takes from the caller's
 * handle, so a provider finds its per-open state without a handle table of
 * its own.
 *
 *   KFILE_OP_READ (0)  OUT buffer: reads up to its length from the
 *                      instance's position and advances it.  Returns the
 *                      bytes transferred (0 at end of file).
 *   KFILE_OP_WRITE (1) IN buffer: writes it.  Returns the bytes written; a
 *                      read-only provider answers KOS_EROFS.
 *   KFILE_OP_SEEK (2)  IN buffer of five bytes: KFS_SEEK_SET/CUR/END, then
 *                      a little-endian signed 32-bit offset.  Returns 0
 *                      with the new position in reply DE (low) and BC
 *                      (high).
 *   KFILE_OP_META (3)  OUT buffer of at least 16 bytes: receives a packed
 *                      `struct kfs_stat` (abi/kos/fs.h).
 *   KFILE_OP_SYNC (4)  flushes the instance.
 *   KFILE_OP_PHASES (5) measurement-only fetch: DE = the
 *                      KFILE_PHASE_CTL_* bits; an OUT buffer receives a
 *                      packed `struct kfile_phases` - the per-step
 *                      timestamps the last block read left in the
 *                      provider.  Only a provider built with the read-path
 *                      instrument (`KOS_IOC_PHASES=1`, the `phase-image`
 *                      make target) serves it; every other provider answers
 *                      KOS_EINVAL (and KOS_ENODEV while it has no media,
 *                      like every `/fs` operation).
 *   KFILE_OP_TRUNCATE (6)  DE = the new length's low word, HL its high
 *                      word (unsigned 32-bit).  Returns 0, or a negative
 *                      errno; a read-only provider answers KOS_EROFS.
 *
 * The instance closes when its last channel goes: the provider declares
 * the release notification, and KOS_OP_RELEASE with DE = 0 (the last
 * unbind, the holder's exit, or an object exec opened and released) ends
 * it.
 */
#define KFILE_OP_READ  0u
#define KFILE_OP_WRITE 1u
#define KFILE_OP_SEEK  2u
#define KFILE_OP_META  3u
#define KFILE_OP_SYNC  4u
#define KFILE_OP_PHASES 5u
#define KFILE_OP_TRUNCATE 6u

/* The steps of one block read the instrument stamps, in order.  Each is
 * recorded as the reading of two free-running CTC channel counters, so no
 * step is lost to a masked window: the delimiter between the provider's
 * steps is the cache decision, between the transport's the reply.
 *
 * The counters are the timer driver's own clock (10 MHz / 256 prescaler,
 * 25.6 us per count): channel 2, which the tick handler reloads every
 * 250 counts, and channel 1, which the instrument programs once for 256.
 * Each stamp stores one byte per channel that increases with time modulo
 * that channel's cycle length; the three deltas between two stamps are
 * then resolved to one count difference through the channel cycles'
 * least common multiple (32,000 counts, 0.8192 s) - see the fetching
 * program's `phase_counts`.  Raw counters, not a clock: one count is
 * 25.6 us and a difference is valid while it stays inside the LCM window
 * and no stamp is torn between the two reads (the reader retries while
 * the longer channel moves).
 */
#define KFILE_PHASE_ENTERED 0u /* /fs read call entered                   */
#define KFILE_PHASE_CACHE   1u /* cache answer decided (hit/miss)         */
#define KFILE_PHASE_SENT    2u /* FS2 request built, handed to the lane   */
#define KFILE_PHASE_REPLY   3u /* reply received and validated            */
#define KFILE_PHASE_ADMIT   4u /* bulk lane admitted (/DCD seen)          */
#define KFILE_PHASE_FIRST   5u /* packet marker's first byte captured     */
#define KFILE_PHASE_LAST    6u /* last payload byte captured              */
#define KFILE_PHASE_COPY    7u /* payload in the provider's buffer        */
#define KFILE_PHASE_CALLER  8u /* copy_out to the caller done             */
#define KFILE_PHASE_RETURN  9u /* provider's read call returned           */
#define KFILE_PHASE_COUNT   10u

/* `flags` bits (valid with KFILE_PHASE_CACHE). */
#define KFILE_PHASE_FLAG_CACHE_HIT 0x01u

/* KFILE_OP_PHASES DE bits.  COLD drops the provider's cache before the
 * fetch answers, so the next read reaches the card; SINGLE (kept until a
 * fetch without it) makes a read fill only the blocks it needs, so a miss
 * is one transfer and its phases are that block's. */
#define KFILE_PHASE_CTL_COLD   0x01u
#define KFILE_PHASE_CTL_SINGLE 0x02u

/* `path` values: the 4.9 copy path of the read's copy_out.  The provider
 * cannot see the caller's buffer (that is what the token is for), so it
 * reports KFILE_PHASE_PATH_UNKNOWN and a fetching program that knows the
 * buffer it passed fills the field in for its own report. */
#define KFILE_PHASE_PATH_A       0u
#define KFILE_PHASE_PATH_B       1u
#define KFILE_PHASE_PATH_C       2u
#define KFILE_PHASE_PATH_UNKNOWN 0xFFu

/**
 * Twenty-four-byte optional FILE read instrument snapshot: two modulo-channel
 * bytes per phase, valid bitmap, flags and path tag. Provider owns singleton
 * capture; caller owns reply copy. Interpret only valid stamps and bounded LCM
 * interval, not a monotonic full clock. SDCC layout is packed without
 * inserted field padding; multibyte fields are little-endian. Size/offset assertions pin layout where present. This record owns no allocation.
 */
struct kfile_phases {
	uint8_t elapsed_1[KFILE_PHASE_COUNT];
	uint8_t elapsed_2[KFILE_PHASE_COUNT];
	uint16_t valid;
	uint8_t flags;
	uint8_t path;
};

/* --- filesystem-namespace protocol (type KOS_TYPE_FS) -------------------
 *
 * `bind(path, 0)` on a provider root - `bind("/fs", 0)` or
 * `bind("/system", 0)` - yields a filesystem-namespace handle: the
 * caller's key to the name operations that act on paths rather than on an
 * open file (architecture 4.10).  `mkdir`, `rmdir`, `unlink`, `rename`
 * and `stat` in `fs.h` build on it; there is no DIRECTORY handle and no
 * universal directory protocol.
 *
 * The application names the target path in a namespace call
 * (kernel/syscall/object.c); the nucleus resolves it and, below `/fs`,
 * forwards the path remainder - the target path with the provider root
 * removed, e.g. `/GAMES` for `/fs/GAMES` - to the filesystem driver.  The
 * operation numbers start at 08h so a dispatch shared with the FILE
 * protocol (0-6 above) tells the two apart without consulting the type.
 *
 * **Nucleus transport.**  Between the nucleus and a filesystem provider
 * the operations travel with the path in HL: NUL-terminated, starting
 * with '/' ("/" for the root), in the fixed VFS workspace, which the
 * driver reads in place.  A provider serves them (and KOS_OP_RELEASE) only
 * to the nucleus (A = 80h):
 *
 *   KFS_OP_MKDIR  (8)  HL = the path to create.
 *   KFS_OP_RMDIR  (9)  HL = the path to remove (must be empty).
 *   KFS_OP_UNLINK (10, 0Ah)  HL = the file to remove.
 *   KFS_OP_RENAME (11, 0Bh)  HL = the source path, DE = the target path.
 *   KFS_OP_STAT   (12, 0Ch)  HL = the path; an OUT buffer of 16 bytes
 *                      receives a packed `struct kfs_stat`.
 *   KFS_OP_OPEN  (13, 0Dh)  HL = the path, DE = KFS_O_* flags; returns
 *                      the provider instance identity (the FS provider's
 *                      `bind`).
 *   KFS_OP_ENUM  (15, 0Fh)  HL = the path, DE = the cookie, an OUT buffer
 *                      the caller's entry array.  Writes up to its length
 *                      of `struct kos_ns_entry` records, returns the entry
 *                      count with the next cookie in reply DE, and is what
 *                      `ns_enum` below `/fs` runs (architecture 4.10).
 *
 * A provider refuses a name operation it cannot serve (ROMFS answers
 * KOS_EROFS for every mutation) and owns the meaning of the path below
 * its root: the FS provider forwards the remainder to the filesystem
 * driver (kernel/vfs/fs.c), which performs it.  An instance closes on its
 * last KOS_OP_RELEASE (above); operation 14 (0Eh) is retired.
 */
#define KFS_OP_MKDIR  8u
#define KFS_OP_RMDIR  9u
#define KFS_OP_UNLINK 10u
#define KFS_OP_RENAME 11u
#define KFS_OP_STAT   12u
#define KFS_OP_OPEN   13u
#define KFS_OP_ENUM   15u

#endif /* KOS_PROTOCOL_H */
