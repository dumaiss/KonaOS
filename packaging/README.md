# Prebuilt KonaOS SDK

`packaging/sdk-starter` is the three-file template repository payload. The release
workflow also attaches it as `konaos-starter-0.3.0.tar.gz`. Copy its two hidden
folders into a new repository (and enable **Template repository** in GitHub's
repository settings), or extract the archive into an empty project directory.
Open that directory in VS Code and choose **Reopen in Container**.

The starter pulls `ghcr.io/dumaiss/konaos-sdk:0.3.0`; it does not build a
Dockerfile or download a second emulator bundle. The image includes the official
`ghcr.io/devcontainers/features/desktop-lite:1` feature and its startup metadata.
Do not add the feature again to the starter: that would install it on each host.
The first open copies the installed SDK's `hello.c` and Makefile into the project
only when neither exists. Existing projects keep their own sources and Makefile.

Use **Ctrl+Shift+B** to run `make` and validate every `build/user/*.exe` with
`exepack.py validate`. This is VS Code's standard default-build-task shortcut.
Use **Tasks: Run Task → KonaOS: run**, or type `make run` in the terminal. Open
<http://localhost:6080> for noVNC (desktop password: `vscode`). Software rendering
is selected for the virtual desktop. Runtime arguments include `--init` and
`--shm-size=1g`. Multi-program Makefiles must select `KOS_RUN`, as usual.

`KOS_FLASH` is the shell-first validation image, because `make run` types its
command at the shell prompt. The production image, which opens KView, is beside
it as `konaos-desktop.bin`. `make run` cannot drive that image. To try a program
or an `.APP` file on the desktop, start it on a card folder of your own:

```sh
/opt/kos-mame/start-desktop.sh -video soft -carddir "$PWD/card"
```

The bundle is Linux AMD64 only; the starter requests that platform explicitly.
ARM hosts need Docker's AMD64 emulation. The image sets `KOS_SDK_ROOT`, `KOS_MAME`,
`KOS_FLASH`, `KOS_OSMAP`, and `KOS_MAME_PLUGINS` to installed paths under `/opt`.
The current SDK runner does not consume `KOS_OSMAP`; it is available to tooling
that supports OS symbol maps.

## Editor accuracy

The only configured include roots are `/opt/kos-sdk/include/abi` and
`/opt/kos-sdk/include`, in SDK compiler order. An empty `compilerPath` prevents
host compiler probing and its implicit system headers. SDCC keyword definitions
support navigation and completion. Microsoft's C/C++ extension has no Z80
IntelliSense mode: configuration cannot give it 16-bit `int` and pointers.
Semantic squiggles are therefore disabled in the starter, including host-width
ABI assertion errors; real diagnostics come from SDCC in the build task.
Do not interpret IntelliSense's sizeof/layout results as target ABI evidence.

## Release procedure

The workflow is ready to publish, but no image or starter repository is published
by merely adding these files. Prepare a GitHub release at a commit containing
this workflow and the matching `config/sdk.mk` version. Attach:

- `kos-sdk-0.3.0.tar.gz` from `make sdk`;
- `zephyr80-mame-linux-x86_64.tar.xz` from the emulator's bundle tool, including
  the shell-first `konaos.bin` and production `konaos-desktop.bin` with their
  maps, plugins and bundled runtime libraries. Build both images first with
  `make image validation-image`, and rebuild MAME if its sources have changed;
- `SHA256SUMS` with SHA-256 entries for both archive basenames.

Publish the release, or dispatch **Publish SDK image and starter** with its tag
if assets were attached afterwards. For a packaging fix, push the fix and manually
dispatch from that branch with the existing release tag as `release_tag`; manual
runs use the selected branch for build configuration and the release tag for
assets. Re-running an old failed run uses its original workflow, so it will not
pick up the fix. The workflow verifies both checksums and the
SDK VERSION, installs SDCC 4.5.0 on Ubuntu 26.04, adds desktop-lite during the CI
build, compiles/validates hello, checks noVNC and runs hello in the virtual desktop
through `make run KOS_RUN_EXIT=1`. A failed check prevents image publication.
Successful publication attaches the starter archive with the correct owner and
version. Existing version tags are refused; advance the SDK version for updates.

For a fork, the workflow derives the GHCR owner and rewrites the starter image
reference. GitHub Actions needs `packages: write` and `contents: write` (declared
in the workflow). Set the GHCR package visibility to **public** after its first
publication so new users can pull anonymously. Verify an anonymous pull before
announcing the release. A separate template repository is created from the
three-file payload; this workflow does not create GitHub repositories.

References: [desktop-lite](https://github.com/devcontainers/features/tree/main/src/desktop-lite),
[prebuilding with devcontainers/ci](https://github.com/devcontainers/ci/blob/main/docs/github-action.md),
[C/C++ configuration](https://code.visualstudio.com/docs/cpp/customize-cpp-settings).
