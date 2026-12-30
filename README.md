# KonaOS

KonaOS is the native operating system for the Zephyr-80: a trusted,
single-tasking Z80 system with LS612 mapped memory, resident drivers, typed
handles and one namespace (`/system`, `/fs`, `/dev`). The local image
starts [KView](UserSoftware/KDesk/README.md) from ROM with or without a card.
Hold Escape through reset for the recovery shell and release it at the prompt.
Type `desktop` there to start KView again. See [boot and recovery](docs/boot.md)
for the serial image and monitor fallback.

## Online documentation

- **[KonaOS Developers Manual](https://dumaiss.github.io/KonaOS/Sites/KonaOS-Developers-Manual/index.html)**
- **[KonaOS Developers Workshop](https://dumaiss.github.io/KonaOS/Sites/KonaOS-Developers-Workshop/index.html)**
- **[KonaOS SDK Reference](https://dumaiss.github.io/KonaOS/Sites/KonaOS-SDK-Reference/index.html)**

## Start writing an application with VS Code

Download the starter project, open its folder in VS Code, and reopen it in a
Dev Container. The starter automatically pulls the prebuilt
`ghcr.io/dumaiss/konaos-sdk:0.3.0` image, which includes SDCC, the KonaOS SDK,
MAME, and the matching OS image. No local SDK or emulator build is required.

1. Install **VS Code**, its **Dev Containers** extension
   (`ms-vscode-remote.remote-containers`), and **Docker**. On Windows, start
   Docker Desktop with its WSL 2 backend and Linux containers enabled.
2. Download [konaos-starter-0.3.0.tar.gz](https://github.com/dumaiss/KonaOS/releases/download/sdk-0.3.0/konaos-starter-0.3.0.tar.gz)
   from the [SDK release](https://github.com/dumaiss/KonaOS/releases/tag/sdk-0.3.0)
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
| Understand the operating system | [KonaOS architecture](docs/architecture.md) | [Glossary and reading map](docs/architecture.md#19-glossary-and-reading-map) |
| Write an application | [VS Code starter setup](#start-writing-an-application-with-vs-code), then [tutorials](docs/tutorials.md) | [SDK](docs/sdk.md), public headers linked there |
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
make KOS_JOBS=1                         # build/konaos.bin
make sdk KOS_JOBS=1                     # build/sys/kos-sdk-0.7.0.tar.gz
```

The SDK version is selected by [config/sdk.mk](config/sdk.mk). Its unpacked
root is `build/sys/kos-sdk-0.7.0/`. Follow the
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

The production image is a 512 KiB ROM image. Follow
[board bring-up](docs/development.md#board-bring-up) to identify and hash the
exact file, program the board with its appropriate external programmer, and
capture reset and device results. Physical board validation remains **PENDING**.
Production uses the video/HID console; serial diagnostics and a serial-console
image have distinct roles. Do not expect a production monitor prompt on serial.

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
