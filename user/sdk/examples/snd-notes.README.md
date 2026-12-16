# snd-notes

Build with `make snd-notes` in the unpacked SDK examples directory.

A manual chord plays first; a timer then advances a parsed phrase in resident caller storage. It stops before storage reuse.

Run `snd-notes.exe` on the card. Sound-source examples demonstrate 120 timer ticks and then stop; they are bounded examples, not full-song players. The note example demonstrates 88 ticks.

Run `make snd-assets` to convert the two shipped local song sources using the SDK tools. Copy `build/snd/*.ztr` and `snd-assets/run-shortwaits.zvg` onto the card. For KRES, use `../tools/kres` to create a .KPR and add a ZTR resource named `song`.
