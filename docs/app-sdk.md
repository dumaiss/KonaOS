# APP packages

An APP is a sealed [KRES container](kres-format.md) with a fixed preview, one native Zephyr-80 executable, and ordinary named resources. Copy the resulting file to the card. Open it in [KView](user-guide.md#programs). In the shell, run an explicit path such as `/fs/SIGNAL.APP` or place the file on the command path. Within each search directory a bare command tries the exact name, `.exe`, then `.app`. Explicit EXE and APP suffixes restrict the search to that name. A selected bad package reports its failure before any later directory can supply a different program.

## Build and inspect

Signal Run is the SDK's hello-world APP. Its source, icon, maze and melody are in `examples/app`. Run `make app` from the kit's `examples` directory to build `build/SIGNAL.APP`. Copy that file to the card root, open it in KView or type `/fs/SIGNAL.APP` in the shell.

Use WASD to collect both beacons and reach the exit. After reaching the exit, press P to save your move count. Press R to restart or Q to quit. The last saved score appears when you return. Sound plays when SOUND and TIMER are available.

Use `apppack.py` with the native executable produced by the normal SDK program rule.

```sh
python3 "$KOS_SDK_ROOT/tools/apppack.py" build/user/signal.exe build/SIGNAL.APP \
  --name "Signal Run" --version "1.0" --author "KonaOS SDK" \
  --description "Collect the beacons and make it to the exit." \
  --icons app/icon.txt --resources app/resources
"$KOS_SDK_ROOT/tools/kres" verify build/SIGNAL.APP
"$KOS_SDK_ROOT/tools/kres" list build/SIGNAL.APP
"$KOS_SDK_ROOT/tools/kres" show build/SIGNAL.APP APPINFO
"$KOS_SDK_ROOT/tools/kres" extract build/SIGNAL.APP EXEC.Z80 build/check.exe
cmp build/user/signal.exe build/check.exe
```

`--type` tells the desktop how the program runs: `kview` for windows on the desktop, `null` for a program without any display, `exclusive` for one that needs the machine for itself, `tui` or `cli` for text programs. Without a type the desktop looks at [the flags of the executable](exe-format.md), which the build sets: programs that write through the console or use libtui run below the menu bar, all others get the whole screen.

One APP can hold two programs: `--kview windows.exe` adds a second executable as the resource `KVIEW.Z80`. The desktop starts that one, in windows, and the shell starts the other, `EXEC.Z80`. KonaM2 is made this way: `km2` is a command in the shell and an editor on the desktop. Both find the same resources with `app_open_self`. Give the APP the type of the first program, `cli` for example, because a desktop from before SDK 1.0.0 does not know `KVIEW.Z80`.

In a source checkout, set `--kres` to the host binary from `make kres-host`. Put the output outside the optional resource directory. Files below the directory become ordinary KRES keys. Reserve the exact keys `APPINFO`, `EXEC.Z80` and `KVIEW.Z80` for the packer. The optional icon text file has six rows of ten digits and sixteen rows of 32 digits, using 0 through 3. Blank separator lines are allowed. The packer validates native bytes, metadata and icon dimensions before replacing an existing destination. Rebuilding from identical inputs produces identical bytes.

## Read application resources

Link with `LIBS=app:kres` and use [the APP helper declarations](../user/sdk/include/kos/app.h). Install the KRES read adapter before using the APP helpers. `app_open_self` queries the current program's canonical source path and reopens it after a directory change. Use the resulting KRES descriptor with ordinary resource readers, then close it after the last resource borrow. Treat removal or replacement of source media as a normal read or validation failure. Use ordinary filesystem paths for user saves. Signal Run uses `/fs/SIGNAL.SAV`.

A launcher calls `app_resolve` to get the current native extent, or `app_resolve_desktop` for the program with windows if there is one. The helper validates the sealed container and closes its reader before publishing the range. Pass the same path and range directly to the bounded foreground loader. An interactive console can use `console_run_extent` to lend and recover its console invitation. Any completed application supplies the full 16-bit status, including FFFFh. The cooperative filesystem model allows replacement of the path between resolution and the loader's reopen.

## APPINFO v1

The ordinary KRES header occupies record 0. The required `APPINFO` resource occupies exactly record 1 at byte 512. Its allocated and used lengths are one record and 512 bytes respectively. The sorted catalog ends the file. The required nonempty `EXEC.Z80` resource contains the unchanged native image. The rest of the payload area is used for ordinary resources.

| Offset | Bytes | Contents |
|---:|---:|---|
| `000h` | 4 | ASCII `KAPP` |
| `004h` | 1 | Format version 1 |
| `005h` | 3 | Flags and reserved bytes, zero |
| `008h` | 32 | Display name, also shown in the Applications menu |
| `028h` | 16 | Version text |
| `038h` | 32 | Author |
| `058h` | 128 | Description |
| `0D8h` | 10 | Reserved, zero |
| `0E2h` | 30 | 10 × 6 icon |
| `100h` | 256 | 32 × 16 icon |

Text is CP850. A full-width field needs no terminator. Writers zero-pad shorter fields. Readers stop at the first NUL or at the field width. Control bytes before NUL invalidate the metadata. Bytes after NUL within a text field are ignored. Reserved fields must be zero.

Icon rows run top to bottom, two pixels per byte with the left pixel in the high nibble. The four indices use KView's existing black, dark grey, light grey and white. An all-zero icon or a pixel outside those indices selects generic artwork for that plane. Bad local identity, version, reserved bytes or text selects the generic preview. Direct preview consumers can check record 1 without opening the catalog. Launch always verifies the current catalog and required keys independently.
