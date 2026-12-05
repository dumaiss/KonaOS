# Audio, streaming and real-time output

## Choosing an audio path

libsnd combines manual SN76489 voice programs, ZVG register streams, ZTR tracker playback and PCM DAC streaming. [snd.h](../user/sdk/include/kos/snd.h) owns APIs/state records; [SOUND ABI](../abi/kos/ksound.h), [reader](../user/sdk/include/kos/reader.h) and [RT ABI](../abi/kos/rt.h) own their contracts. This explains implementation boundaries and actual limitations.

## SOUND sessions

A session owns an exclusive SOUND handle and chooses DIRECT port output or BATCH provider output. Foreground code opens/reads/decodes/refills backing resources; resident tick code consumes published in-memory state. PCM instead installs a common NMI image and uses IOC RT-clock ownership. There is no fixed physical driver-bank dependency.

## Manual, stream and PCM engines

Manual code compiles fixed-size voice programs; assembly advances sixteen descriptors and desired/shadow state. ZVG owns a byte ring and decoder. ZTR owns resident song tables plus whole-order buffers and a resident event/effect/macro engine. PCM owns compressed staging, decoded sample pages, patch state and NMI/foreground producer-consumer indices. Provider code retains hardware release/reset policy.

## Playback contracts

[Public declarations](../user/sdk/include/kos/snd.h) define session, instrument, voice, stream, PCM, status and service operations. `snd_get_info` still queries the provider after open; open is not the only SOUND IPC. DIRECT uses reported ports; BATCH flush uses bounded register/value pairs and can partially reach hardware before failure.

Reader descriptors are copied but callbacks/context/backing storage are borrowed, without close/dup. Positive reader counts must be bounded by the request. [ZTR format](ZTR-Format.md) owns song bytes; player admission is not the full structural validator. `snd_set_rate` accepts 1–180 even without open and updates manual/active rates; it does not protect an already open song from caller changes.

## Resident state and buffers

Manual programs reserve 86 bytes each. Compilation detects overflow, but repeated envelope level transitions mean that this is not a universal-fit proof for every multi-phase envelope. Voice start/off clears the prior voice before compilation, so refusal can leave it idle with partial program bytes. Registry/table/C-flag state is not comprehensively reset by assembly voice initialization.

ZVG uses a 256-byte aligned byte-index ring with one slot empty. Foreground reads at most 64 contiguous bytes per refill and publishes tail after the bytes. ZTR retains orders, a six-byte compact pattern directory, instruments/macros, divisor/loudness and aligned core/companion/five macro pages. Each of two 1024-byte order buffers contains a 64-byte sixteen-channel start/end cursor table followed by selected raw streams; it is not a queue of prepared rows.

### PCM common region

Default compressed staging is 1 KiB at `F800h`; the decoded ring is eight pages at `F000h–F7FFh`. External writable staging allows a twelve-page decoded ring through `FBFFh`. Producer keeps one page empty. State is in the `FC00h` page and the installed NMI image begins at `FC10h`, below the IM2 table. Borrowed external staging/reader contexts remain live through DONE until close, because information queries can reread metadata.

## Preparing, servicing and ticking

Open acquires/negotiates ownership; foreground prepare/refill publishes complete data before tick-visible indices. Manual tick caps elapsed at 16 and adds excess to a wrapping overrun count under the caller-maintained single-stream rule. Resident engine/decoder/output closure and shared mutations must be serialized. Voice install/clear use DI followed by unconditional EI/RET rather than restoring entry IFF; NMI is not masked.

ZVG tick consumes only complete commands, retains incomplete head and counts underrun. END sets DONE without mute writes. Its underrun/error mute emits `9F/BF/DF` (three tone attenuators), not an explicit independent-noise mute. Stop invalidates/flushes whole-card shadow and can affect other desired manual output. Foreground service discards ZVG refill return and ultimately returns the ZTR service result; errors remain latched.

ZTR open reads resident sections forward in bounded windows, optionally checks resident-section CRC and claims voices only on success. Raw patterns are read later, not CRC-covered. Prepare accepts PREPARING/PLAYING/UNDERRUN, publishes order 0 only from PREPARING, and rejects an already READY call. Service attempts one successor order and latches read failure while returning zero. Complete refill publishes one byte last; later service can restore a due order after underrun. Resident tick decodes raw events and fuses effects, notation and five macro slots before rendering, tone 2 before noise. Pause retains song claims; stop forgets source and releases them.

PCM open parses into staging and checks available RT ownership, but this query is not acquisition. Prepare copies/patches the NMI image and prefills with at most 255 reads; play acquires route/hold/clock through `rt_open`. Service makes at most one reader request then produces available pages. NMI pushes AF, reads/OUTs one sample, advances its patched pointer, selects/wraps pages or replays the finished page at producer boundary, then restores AF/RETN. It makes no CALL, DAT switch or SP selection. Foreground publishes write-page only after a page is complete.

PCM pause rate-zero retains route/hold and glides DAC after stopped clock; resume glides before restarting and glides back on refusal. Stop/close ignore secondary RT/card release failures while clearing local ownership.

### Keeping a tracker song playing during a redraw

1. Acquire SOUND and open the source reader. `snd_ztr_open` retains resident tables and the reader context for later pattern fetches. Keep its backing FILE or resource open.
2. Prepare the initial order, then start playback. Have a permanent timer handler advance the ZTR tick engine using elapsed counts. The handler needs its complete code and data closure while application segments change.
3. Between drawing operations, run `snd_ztr_service` in the foreground to prepare a successor order. The publication byte becomes visible only after its contents are ready. Monitor the player status and latched error even when service returns zero.
4. When playback ends or source I/O fails, disable tick delivery before stopping playback and releasing the session. Release the reader backing last. A pause retains voice claims.

A ZVG player refills a command ring instead of preparing tracker orders. A DAC player publishes decoded sample pages for NMI. A large screen redraw can starve any of these producers. Choose the maximum uninterrupted drawing interval using actual refill cost and the time represented by the prepared data.

## Serialization and ownership

Only one of ZVG/ZTR may be tick-active under `snd_tick`. Opens can admit disjoint voice masks in both formats; they do not enforce this exclusion. Manual/stream claims and active manual voices are different checks. Keep tables, tick closure and backing reader lifetime valid until stop/close; foreground file I/O never belongs in the resident decoder/NMI.

PCM query-before-install does not prevent a competing RT user or same-process handler conflict; caller serialization is required before common-memory writes. Observe wrapping page/replay counters often enough; a live two-byte read pointer is not an atomic snapshot. Ring capacity alone does not specify milliseconds without sample rate.

## Underruns, mute and cleanup

Two concrete tick defects remain in source. If both streams are playing, ZVG clobbers HL and `snd_tick` reloads the ZTR count from L: with ZVG wait 200 and elapsed 1, ZVG leaves HL 199 and ZTR receives 199 ticks. Keep formats mutually exclusive. Separately, ZTR mute saves BC but derives its channel-cache address before restoring BC; emitted attenuation output overwrites B with the latch byte. The intended cache write can target another nibble-indexed channel. An unchanged-shadow early return can avoid that overwrite.

Song open/refill failure can leave tables/masks/staging/output changed while state/error latches reset. ZVG DONE and its three-tone mute do not guarantee all voices silent. BATCH failure can discard a failed/short batch after partial OUTs and invalidate shadow without hardware rollback.

PCM early EOF marks no unread source and drains rather than synthesizing `EIO`; codec block validity is trusted beyond admission. Header scalar output can precede a failed name read. Published samples remain after errors; a midpoint drain page can repeat until foreground service notices. Void/zero stop/close does not certify physical shutdown. These limitations are documented without executable repair.

## Timing and capacity

Source capacities include sixteen voices, 86-byte manual programs, 60-pair batch output, 256-byte ZVG ring and two 1024-byte ZTR order buffers. ZTR has separate fixed order/pattern/instrument/macro capacities in [snd_private.h](../user/sdk/snd/src/snd_private.h); the file-format maximum is not a promise every song fits the player.

Ticks must complete within the application's chosen service/timer budget. ZVG may issue repeated resident WRITE commands within one tick with no independent per-tick instruction/write bound. Measure the longest tick with the chosen stream and leave foreground time to refill. Analog output quality requires a board measurement.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Session](../user/sdk/snd/src/snd.c), [card](../user/sdk/snd/src/snd_card.c) | Exclusive SOUND/direct/batch setup |
| [Manual compiler](../user/sdk/snd/src/snd_manual.c), [voice engine](../user/sdk/snd/src/snd_voice.asm), [output](../user/sdk/snd/src/snd_out.asm) | Programs, desired/shadow state and ports |
| [Tick dispatcher](../user/sdk/snd/src/snd_tick.asm), [ZTR-only entry](../user/sdk/snd/src/snd_tick_ztr.asm) | Elapsed accounting and output closure |
| [ZVG producer](../user/sdk/snd/src/snd_zvg.c), [decoder](../user/sdk/snd/src/snd_zvg_dec.asm) | Ring, command consumption and mute |
| [ZTR producer](../user/sdk/snd/src/snd_ztr.c), [decoder](../user/sdk/snd/src/snd_ztr_dec.asm) | Whole-order publication and event/effect/macro playback |
| [PCM foreground](../user/sdk/snd/src/snd_pcm.c), [NMI image](../user/sdk/snd/src/snd_pcm_rt.asm), [codec](../user/sdk/snd/src/snd_pcm_dec.asm) | Staging, ring and real-time sample output |
| [RT wrapper](../user/sdk/src/rt.c), [kernel RT](../kernel/syscall/rt.c), [PCM tool](../tools/pcmconv.py) | Route/clock ownership and host encoding |

## Further reading

[Devices](devices.md) · [Memory/RT](memory.md) · [Readers](filesystem.md) · [ZTR format](ZTR-Format.md) · [CSM language](csm-language.md) · [SN-Track UI](sntrack-ui.md)
