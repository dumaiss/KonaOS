# Driver development

Use this guide to extend a resident provider for KonaOS. Read
[devices](devices.md), [module layout](module-format.md) and the
[bootstrap callback contract](../drivers/include/driver.h) first. Applications
should use SDK APIs; [kernel work](development.md#kernel-development) is a
separate boundary. Drivers import the bootstrap API and resolved dependencies,
not nucleus symbols or application syscall wrappers.

## Start from a provider

For a timer-style provider inspect [timer.json](../drivers/timer/timer.json),
[timer_proto.c](../drivers/timer/timer_proto.c),
[timer_boot.c](../drivers/timer/timer_boot.c) and its assembly hardware paths.
For a composite provider compare
[console-v9958-hid.json](../drivers/console/console-v9958-hid.json) and
[console_proto.c](../drivers/console/console_proto.c). This comparison separates
one endpoint published at several objects from several distinct endpoints.
Choose an unused class/instance only after reviewing the
[protocol class declarations](../abi/kos/protocol.h) and all users. Do not invent
a numeric class in a client to bypass a missing provider contract.

Before implementing, write down the operations, their register arguments,
buffer directions, object selectors, ownership/refusal rules and cleanup policy.
Public protocol forms belong in [protocol.h](../abi/kos/protocol.h); handler,
token and callback contracts belong in `driver.h`. The guide does not redefine
them.

## Author the manifest and select a system

1. Create the manifest with the driver name, boot or init entries and the service declarations. Declare each production object, CODE group, constant area and DATA requirement in [residency.json](../config/residency.json). Give bulk and page-zero storage their own extents and use the corresponding callbacks.
2. Declare endpoint class/instance/version, dispatch symbol, flags and `abi`.
   `"abi": "register"` names an assembly handler entered with the message
   registers; `"abi": "c"` names a C body that the build wraps in a generated
   shim. An endpoint without `abi` is refused. Set `release` and `events`
   when the handler implements those capabilities; explicit flags zero does
   not negate those declarations. Add publications naming the endpoint and
   object. The publication path is distinct from the dependency's resolved
   endpoint number.
3. List symbolic `depends` in the order init expects. The console manifest needs
   INPUT, VIDEO and SERIAL, in that order. Copy retained resolved dependency
   numbers during init: the loader reuses its bootstrap array. Do not save a
   pointer into that transient array.
4. Select the driver in an ordered `systems/NAME.json` alongside its dependencies,
   boot path, store files and after-exit policy. Add object/link rules to the
   repository's [top-level Makefile](../Makefile), following its rules for
   `drivers/timer/` or the console variants in `drivers/console/`. These drivers
   do not have separate Makefiles; a manifest by itself does not build new source. Review
   [the manifest catalogue](../drivers/manifests.md) and
   [system generator](../tools/systemgen.py) for current selection behavior.
5. Build in isolated `BUILD` and `SYSTEM_DIR` paths as shown in
   [image selection](development.md#image-selection). Inspect generated resolved
   manifests, `sys/modules/drivers.man`, the linked map and `konaos.checked.json` in `SYSTEM_DIR`. The builder derives placement and resolves dependencies and publications from these inputs.

In the timer manifest and placement declarations, find its linked code and state objects,
TIMER endpoint, `/dev/timer` object zero and empty dependency list. Then identify
which additional endpoints the console requires. Successful generation should
resolve every required peer and publication; a missing dependency must fail
before treating the image as deployable.

## Implement boot and initialization

Boot runs once in its prepared mapping with IRQs masked and a stable stack. Init follows endpoint and publication registration. Keep code and persistent state in their declared objects. Put persistent state in
zero-initialized driver storage and initialize it deliberately. Hardware state
can survive software restarts: explicitly initialize the device mode, latches
and interrupt source needed by the driver.

Store the immutable API pointer before enabling a path that can use it. Copy
resolved peer numbers, initialize state and claim IRQ sources only when handler
code and context are resident. Use `irq_claim` source constants, not IM2 vector
bytes; the platform owns wiring and the executive owns final IRQ return.

Read `timer_driver_init` for a concrete failure review: CTC2 is claimed before
CTC3. A second-claim failure returns failure without releasing the first. Boot
failure is fatal; it is not transactional rollback. Do not copy this as a
recoverable hot-reload cleanup pattern. Match each init refusal with loader
behavior and record any retained hardware or claims.

## Handlers and the request

Every endpoint is entered as a handler of the channel call
([ipc_call.asm](../kernel/ipc/ipc_call.asm)). The registers on entry are:

| Register | Meaning |
|---|---|
| A | caller identity: the pid, `80h` \| endpoint for a peer driver, `80h` for the nucleus |
| B | operation |
| C | the channel's object |
| DE, HL | the two argument words, as the caller passed them |
| IY | buffer word: bits 0-12 length, bit 13 forward, bits 14-15 direction (1 IN, 2 OUT, 3 INOUT), 0 = no buffer |
| IX | the request token |

The handler returns HL as the signed result (negative is `-errno`) and DE and
BC as two reply words. It must preserve IY and may use every other register:
IX is free, because the dispatcher restores the client's IX itself. The CODE pair and the
declared DATA windows are mapped, and the stack is the driver stack. The
dispatcher masks interrupts and retires the request after the return.

An assembly handler (`"abi": "register"`) takes these registers directly. See
[joy_io.asm](../drivers/joy/joy_io.asm) and the namespace fixture's
[nsdev.asm](../tests/target/ns/nsdev.asm).

A C handler (`"abi": "c"`) is `int16_t body(struct kos_request *r)`. The build
generates its shim from the endpoint record (`tools/kernelplace.py shim`): the
shim is `CALL kos_c_enter`, `CALL body`, `JP kos_c_leave`. The fixed halves
save the caller's IY, lay the registers out as `struct kos_request` on the
driver stack and return the body's result with `r->reply_de` and `r->reply_bc`
(zero unless the body sets them). The body may use IY freely. The shim's
symbol, not the body's, is the endpoint's dispatch entry. The placement
checker pins every shim's bytes and gives it the DATA windows of its driver.
[timer_proto.c](../drivers/timer/timer_proto.c) is a small example.
`KOS_REQ_DIR(r)` and `KOS_REQ_LENGTH(r)` decode the buffer word.

Validate operation, object, buffer direction, length and state before
mutation. Arguments travel by the rule in protocol.h: the first argument goes
in DE (or E), the second in HL. A buffer carries the whole transfer, and its
length is the transfer length. Replies of up to four bytes go back in DE, then
BC. Larger records go to an OUT buffer. A refusal is a negative result; carry
is not part of a provider's return.

## Buffers, tokens and peers

A handler never names a caller's buffer by address. It reaches the buffer only
through the request token, with the direct fixed calls declared in
[driver.h](../drivers/include/driver.h):

- `kos_copy_in(token, offset, dst, length)` and `kos_copy_out(token, offset,
  src, length)` move bytes between the request's buffer and the driver's
  mapped memory within the buffer's extent and direction. They return the
  length moved or `-errno`.
- `kos_bulk_copy_out(token, offset, bulk, length)` copies the driver's cache
  extent straight into an OUT buffer.
- `kos_borrow(token, offset, length, dir, &len)` maps the caller page holding
  `offset` into the DATA window the endpoint does not declare. It returns
  that window's address and the run length clamped to the page.
  `kos_borrow_release()` gives the window back in foreground provider
  context. A valid new borrow replaces the current request's loan. An outer
  request's loan refuses replacement, and returning ends the current loan.
  An endpoint that declares both DATA windows cannot borrow.
- `kos_ipc_call(endpoint, msg)` is a peer call with a `struct kos_ipc_msg`.
  To pass the caller's buffer on, forward it: use buffer = the token plus an
  offset and `word | KOS_IPC_BUF_FORWARD`. The rule is the immediate caller's
  buffer only, by explicit grant. The console forwards each whole request to
  the video or serial driver this way
  ([console_proto.c](../drivers/console/console_proto.c)).

A token is valid only while its request is live. Another request at the same
depth can reuse the token value. Discard the token and borrowed address before
returning. Check every result and
account for short progress before returning.

A copy or a borrow shows the caller's page in a DATA window, so the
handler's stack must not lie in that window. Run on the driver stack, in
fixed memory, or in the same window as the driver memory the copy names
(the copy then borrows the other one). The copies refuse with `-EINVAL`
when the stack is inside the window they would borrow. For a borrow, keep
the private stack and the run-length output pointer outside the requested
window.

The init entry receives the `driver_api` table for the services that do not
name a request: the bulk callbacks, the console hooks, IRQ claim and release,
`event_post`, and the font span. Choose ordinary copies for modest transfers.
For endpoint-owned bulk storage, use the bulk callbacks and pass driver-side
extents that do not wrap; the helper predicates alone do not prove the
arithmetic safe. For a mapped page-zero span (`bulk_map`), keep code and stack
in surviving CODE, fixed or common storage, and close the span before
returning. The dispatcher restores entry zero if the retiring request left
its span open. While the span is open the bulk callbacks, `kos_bulk_copy_out`
and `kos_borrow` refuse. See
[driver state and cache](devices.md#driver-state-and-cache-storage).

For exclusive access, identify the process owner, reject competing acquisitions,
and implement release notification so ordinary close and process teardown can
stop the device and clear ownership. Compare
[sound dispatch](../drivers/sound/sound_proto.c) and
[SIO dispatch](../drivers/sio/sio_proto.c). Test close after partial setup as well
as normal release; clearing local ownership is not evidence that every hardware
stop succeeded. A shared timer clock is not an exclusive resource merely because
it has a handle.

## Interrupt and mapping review

Use a short, resident handler/context with no blocking I/O, bulk-span work or
nested peer call. In an IRQ handler the copy services, bulk callbacks and
`kos_ipc_call` refuse with `-KOS_EBUSY`. `kos_borrow` returns NULL and
`kos_borrow_release` requires foreground context. Post events through
`event_post` rather than
calling application handlers directly. IRQ and NMI are different entry paths;
a driver IRQ handler does not acquire permission to implement a general NMI
routine. RT ownership and common-resident restrictions are described by
[memory](memory.md#reachability-during-interruptions) and
[the RT ABI](../abi/kos/rt.h).

Drivers execute with prepared CODE and DATA, mapped by the channel call's
comparing writers. The outer request uses the fixed driver stack. A peer call
restores the caller's windows when it returns. Check each service against its
declared mapping and stack assumptions. Use the published callbacks to borrow
page zero or to reach physical bulk storage. Preserve the callback table's
order and field layout: there is no version negotiation that would make an
incompatible insertion safe.

## Validate and debug

1. Build the selected system in isolated outputs. Inspect the checked link, resolved peers and publications. Check CODE, DATA, cache and font sizes and alignment against their declared apertures and owners.
2. Exercise a normal caller, invalid operation/object, wrong buffer direction,
   out-of-range extent, ownership conflict and release after failed setup. Keep
   tests focused on the changed provider. A dispatch return alone does not prove
   peripheral completion; read status or wait as required by the device.
3. Exercise required-driver absence and init refusal using an appropriate image.
   The loader prints `no image` for missing recovery metadata, `endpoint`
   for endpoint capacity failure, `publication` for publication failure and
   `invalid` for other rejected records or entries. Required-driver failure
   stops boot. Capture the transcript and image hash.
4. For interrupts, verify source admission/conflict/release, resident context,
   mapping restoration and event delivery. In simulator stops record both PC and
   page identity. Trace device status and acknowledgments separately from CPU
   handler entry. Instrumentation can change timing.
5. Follow [board bring-up](development.md#board-bring-up) on physical hardware and
   retain cold reset versus software restart observations. Record pin/wiring and
   source timing separately. Identify the board, ROM image and peripherals used for each observation.

Keep API/header contracts, source walkthroughs, architecture references and this
procedure aligned when changing a driver. Report a source discrepancy separately;
do not conceal retained state with an unconditional-cleanup promise.
