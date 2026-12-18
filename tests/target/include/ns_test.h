/* KonaOS namespace acceptance test contract (test artifact).
 *
 * Shared by the `nsdev` synthetic publisher (tests/target/ns/nsdev.asm), its
 * driver manifest (tests/ns/manifests/nsdev.json), the client programs
 * (tests/ns/ns.c, tests/ns/nschild.c) and the simulator replay.  It is the
 * namespace conformance protocol, never the ABI: the object lifecycle, the
 * argument blocks and the FILE protocol come from abi/kos/object.h and
 * abi/kos/protocol.h, and every constant here belongs to the acceptance
 * set.
 *
 * The image boots the real SIO and console drivers plus this one
 * synthetic publisher, so the DEVICE provider's table carries production
 * metadata (`/dev/serial/0`, `/dev/console`) beside two test-only names
 * that give the rehearsal a second and third protocol type and a second
 * grouping container:
 *
 *   /dev/input/keyboard  INPUT  -> object 1 of the synthetic endpoint
 *   /dev/video           VIDEO  -> object 2 of the same endpoint
 *
 * The endpoint is a channel-call (register) provider that declares
 * release and events.  Its replies are deterministic, so a call that
 * arrives at the wrong endpoint or with the wrong object cannot pass:
 *
 *   NS_OP_PING    HL = NS_MAGIC, DE = the caller's DE
 *   NS_OP_WHOAMI  HL = NS_MAGIC, DE = object << 8 | caller identity
 *   NS_OP_STATE   HL = requests served, DE = releases << 8 | acquires,
 *                 BC = subscribes << 8 | object of the last subscribe
 *   NS_OP_EVENTS  HL = unsubscribes, DE = object 1's subscription << 8 |
 *                 object 2's (0 = none)
 *   KOS_OP_ACQUIRE, KOS_OP_RELEASE  counted; HL = 0
 *   KOS_OP_SUBSCRIBE  DE = 0 clears the object's subscription (counted);
 *                 otherwise one subscriber per object, like a timer: EBUSY
 *                 while one is held, else held and counted; HL = 0
 *
 * Any other operation is EINVAL.
 */

#ifndef KONAOS_TARGET_NS_TEST_H
#define KONAOS_TARGET_NS_TEST_H

/* Test-only driver class: 1-8 are the production driver classes
 * (abi/kos/protocol.h), 16+ is the IPC image's synthetic set. */
#define NS_CLASS_DEV 30u

#define NS_OP_PING   0u
#define NS_OP_WHOAMI 1u
#define NS_OP_STATE  2u
#define NS_OP_EVENTS 3u

/* The synthetic publisher's fixed reply: 'N' 'S'. */
#define NS_MAGIC 0x4E53u

/* The publication objects the manifest declares. */
#define NS_OBJECT_KEYBOARD 1u
#define NS_OBJECT_VIDEO    2u

#endif /* KONAOS_TARGET_NS_TEST_H */
