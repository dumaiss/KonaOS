# snd-zvg

Build with `make snd-zvg` in the unpacked SDK examples directory.

The selected chip (0..3) plays a pre-rendered ZVG through a reader borrowing a file handle.

Run `snd-zvg.exe /fs/run-shortwaits.zvg 2` on the card. Sound-source examples demonstrate 120 timer ticks and then stop; they are bounded examples, not full-song players. The note example demonstrates 88 ticks.

Run `make snd-assets` to convert the two shipped local song sources using the SDK tools. Copy `build/snd/*.ztr` and `snd-assets/run-shortwaits.zvg` onto the card. For KRES, use `../tools/kres` to create a .KPR and add a ZTR resource named `song`.
