# snd-ztr-file

Build with `make snd-ztr-file` in the unpacked SDK examples directory.

The file handle and reader remain alive while foreground service refills tracker orders.

Run `snd-ztr-file.exe /fs/night-market.ztr` on the card. Sound-source examples demonstrate 120 timer ticks and then stop; they are bounded examples, not full-song players. The note example demonstrates 88 ticks.

Run `make snd-assets` to convert the two shipped local song sources using the SDK tools. Copy `build/snd/*.ztr` and `snd-assets/run-shortwaits.zvg` onto the card. For KRES, use `../tools/kres` to create a .KPR and add a ZTR resource named `song`.
