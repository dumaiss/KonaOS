# KonaOS

KonaOS is the native operating system for the Zephyr-80, a Z80 computer with
LS612 mapped memory. It runs several programs at once, with windows on the
desktop [KView](UserSoftware/KDesk/README.md) or from a shell. Drivers, desktop
and shell are in ROM, so it starts with or without a card. Programs are trusted:
nothing protects one from another.

![A tour of the desktop: a folder, a program in Modula-2 that is corrected, built and started, and the game West of House](docs/images/readme/tour.gif)

*Recorded in the emulator; waiting times are cut out. The editor is M2 Studio, part of the Modula-2 system KonaM2, which is not published yet. The game is [West of House](https://github.com/dumaiss/WestOfHouse).*

| Files | Shell |
|---|---|
| ![A window of the file browser with the contents of the card](docs/images/readme/files.png) | ![The shell below the menu bar of the desktop](docs/images/readme/shell.png) |

**[Using KonaOS](docs/user-guide.md)** explains the desktop, the files and the shell.

## Online documentation

- **[KonaOS Developer's Guide](https://dumaiss.github.io/KonaOS/KonaOS%20Developer's%20Guide.html)**
- **[KonaOS Developer's Workshop](https://dumaiss.github.io/KonaOS/KonaOS%20Developer's%20Workshop.html)**
- **[KonaOS SDK Reference](https://dumaiss.github.io/KonaOS/KonaOS%20SDK%20Reference.html)**
- **[KonaOS Alteration Guide](https://dumaiss.github.io/KonaOS/KonaOS%20Alteration%20Guide.html)**: changing KonaOS itself, drivers, ports

Each manual is one HTML file that also works without a network. To print or read offline there are PDFs:
[Developer's Guide](docs/KonaOS-Developers-Guide.pdf), [Workshop](docs/KonaOS-Developers-Workshop.pdf),
[SDK Reference](docs/KonaOS-SDK-Reference.pdf) and [Alteration Guide](docs/KonaOS-Alteration-Guide.pdf).

## Start writing an application with VS Code

Download the starter project, open its folder in VS Code, and reopen it in a
Dev Container. The starter automatically pulls the prebuilt
`ghcr.io/dumaiss/konaos-sdk:1.0.0` image, which includes SDCC, the KonaOS SDK,
MAME, and the matching OS image. No local SDK or emulator build is required.

1. Install **VS Code**, its **Dev Containers** extension
   (`ms-vscode-remote.remote-containers`), and **Docker**. On Windows, start
   Docker Desktop with its WSL 2 backend and Linux containers enabled.
2. Download [konaos-starter-1.0.0.tar.gz](https://github.com/dumaiss/KonaOS/releases/download/sdk-1.0.0/konaos-starter-1.0.0.tar.gz)
   from the [SDK release](https://github.com/dumaiss/KonaOS/releases/tag/sdk-1.0.0)
   and extract it into a new, empty project folder. Keep both `.devcontainer`
   and `.vscode`, including their contents. These folders may be hidden in your
   file browser.
3. In VS Code, choose **File → Open Folder** and select that project folder.
   Open the Command Palette and choose **Dev Containers: Reopen in Container**.
   Wait for the image download and container setup to finish.
4. The starter creates **`hello.c` and `Makefile`** in your workspace on first
   setup, provided neither file already exists. Edit `hello.c`, then press
   **Ctrl+Shift+B** to build and validate `build/user/hello.exe`.
5. Run **Tasks: Run Task → KonaOS: run**, or type `make run` in VS Code's
   integrated terminal. Open **<http://localhost:6080>**, connect to the noVNC
   desktop with password **`vscode`**, and view the emulator there. If VS Code
   forwards a different local port, use the link in its **Ports** panel.

The starter archive supplies the `.devcontainer` configuration, IntelliSense
settings, build/run tasks, and hello-world initialization. Download it even if
you have already pulled the Docker image: an image-only Dev Container
configuration does not automatically add those project files or settings.
Your application sources stay in the project folder on your machine.

To initialize an existing empty workspace manually, run these commands in the
container's integrated terminal:

```sh
cp -n /opt/kos-sdk/template/Makefile /opt/kos-sdk/template/hello.c .
make
make run
```

The emulator image targets Linux AMD64; ARM machines need Docker's AMD64
emulation. See the [starter and image guide](packaging/README.md) for editor
limitations and release details, then follow the [application tutorials](docs/tutorials.md).

## Where to start

| Task | Practical route | Contracts and explanation |
|---|---|---|
| Use the machine | [User guide](docs/user-guide.md) | [Settings](docs/settings.md), [boot and recovery](docs/boot.md#reset-to-launcher) |
| Understand the operating system | [KonaOS architecture](docs/architecture.md), [measurements](docs/measurements.md) | [Glossary and reading map](docs/architecture.md#19-glossary-and-reading-map) |
| Write an application | [VS Code starter setup](#start-writing-an-application-with-vs-code), then [tutorials](docs/tutorials.md), among them [a desktop program](docs/tutorials.md#6-write-a-desktop-program) | [SDK](docs/sdk.md), [KView SDK](docs/kview-sdk.md), public headers linked there |
| Write or change a driver | [Driver development](docs/driver-development.md) | [Devices](docs/devices.md), [module format](docs/module-format.md), [driver callbacks](drivers/include/driver.h) |
| Work on the kernel | [Kernel development](docs/development.md#kernel-development) | [Architecture](docs/architecture.md), [memory](docs/memory.md), [ABI](docs/abi.md) |
| Build or diagnose an image | [Build and debug](docs/development.md#build-and-debug) | [Boot](docs/boot.md), [boot loader](docs/loader.md), [monitor](docs/monitor.md) |
| Maintain documentation | [Structure](docs/documentation/STRUCTURE.md), [style](docs/documentation/STYLE.md) | [Templates](docs/documentation/TEMPLATES.md), [traceability](docs/documentation/TRACEABILITY.md) |

## Building KonaOS and the SDK from source

The starter setup above already includes the built SDK and emulator. Use these
steps when developing the OS itself or rebuilding the SDK.

Use GNU Make, SDCC 4.5 with Z80 tools (`sdcc`, `sdasz80`, `sdldz80`,
`sdar`, `makebin`), Python 3 and a host C compiler for native host utilities
and the simulator library. Run these commands from the source checkout:

```sh
make KOS_JOBS=1                         # build/konaos.bin, for the emulator
make flash-image KOS_JOBS=1             # build/konaos-flash.bin, for a flash chip
make sdk KOS_JOBS=1                     # build/sys/kos-sdk-1.0.0.tar.gz
```

The SDK version is selected by [config/sdk.mk](config/sdk.mk). Its unpacked
root is `build/sys/kos-sdk-1.0.0/`. Follow the
[standalone tutorial](docs/tutorials.md#1-build-and-run-a-program) to build a
program without rebuilding the OS. Emulator execution additionally needs MAME,
a compatible image/map and the KonaOS plugin; ordinary compilation does not.

[Image selection](docs/development.md#image-selection) explains isolated
`BUILD`/`SYSTEM_DIR` outputs and focused image targets. `make check` performs a
clean rebuild and broad validation of the OS and application fixtures. It is not
required to set up the starter or build your own application. `make clean` deletes `build*` directories. Preserve required
artifacts and read the [validation workflow](docs/development.md#validation-and-measurement)
before either command. A build target's existence is not hardware acceptance.

## Running on a board

The flash chip gets KonaOS and its [boot loader](docs/loader.md) once with an
external programmer: `make flash-image` writes `build/konaos-flash.bin`, 512 KiB.
After that the machine updates itself, from the card with `kflash` or from a PC
over the serial port. [Board bring-up](docs/development.md#board-bring-up) has the
checks for the first start. KonaOS runs on the Mk2 board since January 2027, with
I/O Controller firmware 78: display, keyboard, mouse, card, desktop and programs.
The full test suites run in the simulator and in MAME. The production image uses
screen and keyboard, and the serial port for the loader and for diagnostics.

## Tree

| Path | Purpose |
|---|---|
| `boot/`, `kernel/` | Reset/bootstrap and nucleus |
| `drivers/` | Resident drivers, manifests and driver callback interface |
| `abi/kos/`, `formats/` | Public records and container layouts |
| `platform/`, `config/`, `linker/`, `systems/` | Board, residency, link and image selection |
| `mk/kos.mk`, `user/sdk/` | Program rule, libraries, headers and examples |
| `user/`, `UserSoftware/` | System programs and applications |
| `tools/`, `tests/` | Host utilities and software validation |
| `docs/` | Architecture, practical guides and validation records |

See [LICENSE](LICENSE).
