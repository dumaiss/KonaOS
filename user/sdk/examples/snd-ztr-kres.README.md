# snd-ztr-kres

Build with `make snd-ztr-kres` in the unpacked SDK examples directory.

The resource and parent container remain open while foreground service supplies tracker orders.

Run `snd-ztr-kres.exe /fs/music.kpr song` on the card. Sound-source examples demonstrate 120 timer ticks and then stop; they are bounded examples, not full-song players. The note example demonstrates 88 ticks.

Run `make snd-assets` to convert the two shipped local song sources using the SDK tools. Copy `build/snd/*.ztr` and `snd-assets/run-shortwaits.zvg` onto the card. For KRES, use `../tools/kres` to create a .KPR and add a ZTR resource named `song`.

Create and populate the container on the host:

```sh
../tools/kres create build/snd/music.kpr
../tools/kres import build/snd/music.kpr build/snd/night-market.ztr song
../tools/kres verify build/snd/music.kpr
```

Copy `build/snd/music.kpr` to `/fs/music.kpr` on the card.
